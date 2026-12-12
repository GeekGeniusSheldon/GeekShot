//! Makes the native mods' registry, `$OUT_DIR/registry.rs` (included by `src/registry.rs`), from the built-in mods'
//! folders: each `game/mods/<name>/` with a `Cargo.toml` is a Rust mod, its crate `sysmod-<name>` (a member of the
//! workspace and of this crate's `[dependencies]`, which `tests/registry.rs` holds to the folders); one with no crate
//! and no runtime is its declarations alone (`api::mods::Declarations`).
//!
//! Each mod's manifest (`mod.toml`) is read here by the game's own reader (`api::manifest::native::parse`, `api` without its
//! `runtime` feature): a bad one fails the build, naming the mod and the reader's error. The registry embeds the file
//! and parses it once, at its first use, into the `&'static Manifest` the loader, the menu and the input read; the
//! constructor (`sysmod_<name>::new`) runs only when the loader starts the mod.

use std::fmt::Write as _;
use std::path::{Path, PathBuf};

/// One built-in Rust mod: its folder's name and what the registry names of it.
struct Found {
    name: String,
    json: PathBuf,
    /// Its crate's name in Rust, `sysmod_<name>` with `_` for `-`; `None` for declarations alone.
    krate: Option<String>,
    /// Its `src/hooks.rs` has `ENGINE_CALLBACKS` (engine callbacks on its outcome sites).
    engine: bool,
}

fn main() {
    let dir = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").expect("cargo sets CARGO_MANIFEST_DIR"));
    let mods = dir.join("../../mods");
    println!("cargo::rerun-if-changed={}", mods.display());
    let mut found = Vec::new();
    // (the one walk of the built-in Rust mods' folders: the schema crate's, which api's table of them takes too)
    let root = dir.join("../../..");
    let folders = schema::system_mods::native_folders(&root).unwrap_or_else(|e| panic!("{}: {e}", mods.display()));
    for e in std::fs::read_dir(&mods).unwrap_or_else(|e| panic!("{}: {e}", mods.display())).filter_map(Result::ok) {
        let name = e.file_name().to_string_lossy().into_owned();
        assert!(
            !e.path().join("Cargo.toml").is_file() || folders.iter().any(|f| f.name == name),
            "game/mods/{name}: a built-in Rust mod has a manifest (mod.toml)"
        );
    }
    // (the built-in mods' `reshade/` folders, embedded as they are: Longshot's own ReShade presets)
    let mut reshade = Vec::new();
    for f in folders {
        let dir = f.path.join("reshade");
        if dir.is_dir() {
            println!("cargo::rerun-if-changed={}", dir.display());
            let mut files = Vec::new();
            walk(&dir, "", &mut files);
            files.sort();
            reshade.push((f.name.clone(), files));
        }
        let (at, json) = f.manifest_file().unwrap_or_else(|e| panic!("{e}"));
        found.push(read(&f.path, f.name, &at, json));
    }
    let out = PathBuf::from(std::env::var("OUT_DIR").expect("cargo sets OUT_DIR"));
    std::fs::write(out.join("registry.rs"), render(&found) + &render_reshade(&reshade))
        .expect("registry.rs is written");
    let branding = root.join("assets/branding");
    // (the Hero is drawn at 168 px at 1080p; the menu's mark is smaller still)
    for (name, side) in [("longshot-hero.png", 336), ("longshot-standalone.png", 128)] {
        ui_mark(&branding.join(name), &out.join(name), side);
    }
}

/// Make a smaller rendition at build time, preserving the colours at translucent edges.
fn ui_mark(src: &Path, dst: &Path, side: u32) {
    use content::assets::png::{decode_rgba, encode_rgba};

    println!("cargo::rerun-if-changed={}", src.display());
    let read = std::fs::read(src).unwrap_or_else(|e| panic!("{}: {e}", src.display()));
    let img = decode_rgba(&read, 1024).unwrap_or_else(|e| panic!("{}: {e}", src.display()));
    let longest = img.width.max(img.height);
    if longest <= side {
        std::fs::write(dst, read).unwrap_or_else(|e| panic!("{}: {e}", dst.display()));
        return;
    }
    let fit = |n: u32| ((n * side + longest / 2) / longest).max(1);
    let (w, h) = (fit(img.width), fit(img.height));
    let mut rgba = Vec::with_capacity((w * h * 4) as usize);
    // (box filter: pixel overlap in units of 1/w by 1/h of a source pixel)
    for y in 0..h {
        for x in 0..w {
            let (left, right) = (x * img.width, (x + 1) * img.width);
            let (top, bottom) = (y * img.height, (y + 1) * img.height);
            let mut rgb = [0_u64; 3];
            let mut alpha = 0_u64;
            for sy in top / h..bottom.div_ceil(h) {
                let dy = bottom.min((sy + 1) * h) - top.max(sy * h);
                for sx in left / w..right.div_ceil(w) {
                    let dx = right.min((sx + 1) * w) - left.max(sx * w);
                    let i = ((sy * img.width + sx) * 4) as usize;
                    let a = u64::from(dx * dy) * u64::from(img.rgba[i + 3]);
                    alpha += a;
                    for (sum, byte) in rgb.iter_mut().zip(&img.rgba[i..i + 3]) {
                        *sum += u64::from(*byte) * a;
                    }
                }
            }
            let area = u64::from(img.width * img.height);
            rgba.extend(
                rgb.map(|sum| {
                    u8::try_from((sum + alpha / 2).checked_div(alpha).unwrap_or(0)).expect("a weighted byte")
                }),
            );
            rgba.push(u8::try_from((alpha + area / 2) / area).expect("a weighted alpha"));
        }
    }
    let png = encode_rgba(w, h, &rgba).expect("the rendition's dimensions match its pixels");
    std::fs::write(dst, png).unwrap_or_else(|e| panic!("{}: {e}", dst.display()));
}

/// Every file under `dir` as (path from the pack's root, its path on this PC).
fn walk(dir: &Path, rel: &str, out: &mut Vec<(String, PathBuf)>) {
    for e in std::fs::read_dir(dir).unwrap_or_else(|e| panic!("{}: {e}", dir.display())).filter_map(Result::ok) {
        let name = e.file_name().to_string_lossy().into_owned();
        let at = if rel.is_empty() { name } else { format!("{rel}/{name}") };
        if e.path().is_dir() {
            walk(&e.path(), &at, out);
        } else {
            out.push((at, e.path()));
        }
    }
}

/// The built-in mods that ship ReShade presets: each one's name and files.
type ReShade = (String, Vec<(String, PathBuf)>);

fn render_reshade(packs: &[ReShade]) -> String {
    let mut o = format!(
        "\n/// A built-in mod's `reshade/` folder: (mod id, its files' paths there and bytes).\n\
         pub type NativeReshade = (&'static str, &'static [(&'static str, &'static [u8])]);\n\n\
         /// The built-in mods' `reshade/` folders.\n\
         pub static NATIVE_RESHADE: [NativeReshade; {}] = [\n",
        packs.len()
    );
    for (name, files) in packs {
        let _ = writeln!(o, "    (\"system/{name}\", &[");
        for (rel, path) in files {
            let _ = writeln!(o, "        ({rel:?}, include_bytes!({:?})),", path.display().to_string());
        }
        o.push_str("    ]),\n");
    }
    o.push_str("];\n");
    o
}

/// A mod's folder read and checked: its crate named as the registry names it, its manifest (`at`, the file `json`)
/// the reader's.
fn read(folder: &Path, name: String, at: &str, json: PathBuf) -> Found {
    let cargo = folder.join("Cargo.toml");
    let hooks = folder.join("src/hooks.rs");
    // (only the files there: cargo runs a build script again each time a file it names is missing, and the walk of
    // game/mods above (its rerun-if-changed) sees one added)
    for f in [&cargo, &folder.join("mod.toml"), &hooks] {
        if f.exists() {
            println!("cargo::rerun-if-changed={}", f.display());
        }
    }
    let package = format!("sysmod-{name}");
    let krate = cargo.is_file().then(|| {
        let toml = std::fs::read_to_string(&cargo).unwrap_or_else(|e| panic!("{}: {e}", cargo.display()));
        assert!(
            toml.lines().any(|l| l.trim() == format!("name = \"{package}\"")),
            "game/mods/{name}: a built-in Rust mod's crate is named {package} (its Cargo.toml's [package] name)"
        );
        package.replace('-', "_")
    });
    let text = std::fs::read_to_string(&json).unwrap_or_else(|e| panic!("{at}: {e}"));
    match api::manifest::native::parse(&text) {
        Ok(n) if n.manifest.id == format!("system/{name}") => {}
        Ok(n) => panic!("{at}: its id is {}, not system/{name}", n.manifest.id),
        Err(e) => panic!("{at} is refused: \"{}\": {}", e.field, e.message),
    }
    let engine = std::fs::read_to_string(&hooks).is_ok_and(|s| s.contains("pub const ENGINE_CALLBACKS"));
    Found { krate, json, engine, name }
}

fn render(found: &[Found]) -> String {
    let mut o = String::from(
        "// Generated by longshot-game's build.rs from game/mods/*/ (each folder with a Cargo.toml). Do not edit.\n\n",
    );
    for f in found {
        let _ = writeln!(
            o,
            "static {}: std::sync::LazyLock<api::Manifest> = std::sync::LazyLock::new(|| {{\n    \
             // (checked by the build: never refused here)\n    \
             match api::manifest::native::parse(include_str!({:?})) {{\n        \
             Ok(n) => n.manifest,\n        \
             Err(e) => unreachable!(\"game/mods/{}'s manifest was checked at the build: {{e:?}}\"),\n    }}\n}});\n",
            upper(&f.name),
            f.json.display().to_string(),
            f.name
        );
    }
    let _ = writeln!(
        o,
        "/// The native system mods, compiled in: each folder's name, its `mod.toml` and its constructor, in the order \
         they load.\npub static NATIVE_MODS: [api::mods::NativeMod; {}] = [",
        found.len()
    );
    for f in found {
        let _ = writeln!(
            o,
            "    api::mods::NativeMod {{\n        name: {:?},\n        json: include_str!({:?}),\n        parsed: &{},\n        \
             ctor: || -> Box<dyn api::mods::Mod> {{ Box::new({}) }},\n    }},",
            f.name,
            f.json.display().to_string(),
            upper(&f.name),
            f.krate.as_deref().map_or_else(|| "api::mods::Declarations".to_owned(), |k| format!("{k}::new()"))
        );
    }
    let _ = writeln!(o, "];\n");
    let engine: Vec<String> = found
        .iter()
        .filter_map(|f| Some(format!("{}::hooks::ENGINE_CALLBACKS", f.krate.as_ref().filter(|_| f.engine)?)))
        .collect();
    let _ = writeln!(
        o,
        "/// The built-in mods' engine callbacks on their outcome sites (each crate's `hooks::ENGINE_CALLBACKS`).\n\
         pub static NATIVE_ENGINE: [&[(&str, game_sites::SiteFn)]; {}] = [{}];",
        engine.len(),
        engine.join(", ")
    );
    o
}

/// A folder's name as a static's: `MANIFEST_` and upper case, `_` for `-`.
fn upper(name: &str) -> String {
    format!("MANIFEST_{}", name.to_ascii_uppercase().replace('-', "_"))
}
