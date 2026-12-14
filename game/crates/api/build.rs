//! Makes the API's bindings from the schema (`game/modapi/schema/*.toml`): `$OUT_DIR/bindings.rs`, included by
//! `src/bindings.rs` (and `$OUT_DIR/permissions.rs`, their permissions alone, without the feature `runtime`), and the table of the system mods' folders (`game/mods`): `$OUT_DIR/system_mods.rs`, included by
//! `src/system.rs`; and the API's TypeScript declarations, `$OUT_DIR/longshot.d.ts`, which `src/bindings.rs` holds as
//! `DTS` for the mod tools (a mod's `types/`). The schema crate reads and checks both and writes them.
//!
//! The system mods' table covers their compiled screen effects (`gen/shaders/mods`), so this first makes Longshot's
//! compiled shaders current with the pinned glslang (the `gen-shaders` crate: nothing written when its STAMP says
//! they are), and a plain `cargo build` after `mise install` just works. With no pinned glslang, a tools or
//! tests build leaves the system mods whose effects are not compiled out of the table (the game trusts none of that
//! name) and says so in one warning; a game build (`--profile game`, or `LONGSHOT_REQUIRE_SHADERS=1`) needs them and
//! stops.

use std::path::{Path, PathBuf};

fn main() {
    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").expect("cargo sets CARGO_MANIFEST_DIR"));
    let root = manifest.join("../../..");
    let dir = root.join("game/modapi");
    println!("cargo::rerun-if-changed={}", dir.display());
    // (a system mod's files are in its tree hash: any change makes the table again)
    println!("cargo::rerun-if-changed={}", root.join("game/mods").display());
    // (and their compiled screen effects, gen-shaders': in the hash too)
    println!("cargo::rerun-if-changed={}", root.join(schema::system_mods::COMPILED_DIR).display());
    // (what the compile reads and writes: it runs again only when one changes)
    for rel in ["tools.lock", "gpu/vk/shaders", "gpu/vk/host_shaders", "gen/shaders/STAMP"] {
        println!("cargo::rerun-if-changed={}", root.join(rel).display());
    }
    println!("cargo::rerun-if-env-changed=LONGSHOT_GLSLANG");
    println!("cargo::rerun-if-env-changed=LONGSHOT_REQUIRE_SHADERS");
    let out = PathBuf::from(std::env::var("OUT_DIR").expect("cargo sets OUT_DIR"));
    let game = std::env::var("LONGSHOT_REQUIRE_SHADERS").is_ok_and(|v| v == "1")
        || schema::system_mods::game_profile(&out.to_string_lossy());
    let compiled = compile_shaders(&root);
    let schema = match schema::Schema::load(&root) {
        Ok(s) => s,
        Err(e) => panic!("the mod API's schema: {e}"),
    };
    std::fs::write(out.join("bindings.rs"), schema::emit::rust(&schema)).expect("bindings.rs is written");
    // (without the feature `runtime`, the manifest's reader alone: the permissions' part of the bindings)
    std::fs::write(out.join("permissions.rs"), schema::emit::rust_permissions(&schema))
        .expect("permissions.rs is written");
    // (a game build is never made with a system mod left out: its compiled effects must be there)
    let (table, left) = match schema::emit::system_mods_rust_leaving(&schema, !game && !compiled) {
        Ok(t) => t,
        Err(e) => panic!("the system mods' table: {e}"),
    };
    if !left.is_empty() {
        println!(
            "cargo::warning=no glslang {}: the system mods {} are left out of the table (not trusted) in this build; \
             `mise run tools` then `mise run shaders` compiles their screen effects",
            gen_shaders::pinned_version(&root).unwrap_or_else(|| "pinned in tools.lock".into()),
            left.join(", ")
        );
    }
    std::fs::write(out.join("system_mods.rs"), table).expect("system_mods.rs is written");
    // (without the feature `runtime` too: each script system mod's mod.toml, which the builder holds mods' network
    // grants to: build_driver::net)
    let manifests = match schema::system_mods::read_leaving(&schema, !game && !compiled) {
        Ok((mods, _)) => mods
            .mods
            .iter()
            .map(|m| {
                format!(
                    "    ({:?}, include_bytes!({:?})),\n",
                    m.name,
                    root.join(&m.rel).join("mod.toml").display().to_string()
                )
            })
            .collect::<String>(),
        Err(e) => panic!("the system mods' manifests: {e}"),
    };
    std::fs::write(
        out.join("system_manifests.rs"),
        format!("/// Each script system mod's folder name and its `mod.toml`.\npub static SYSTEM_MANIFESTS: &[(&str, &[u8])] = &[\n{manifests}];\n"),
    )
    .expect("system_manifests.rs is written");
    // (each script system mod's TypeScript compiled ahead, as the game would at its start: system::precompiled)
    let js = match precompile_system_mods(&schema, !game && !compiled, &out) {
        Ok(t) => t,
        Err(e) => panic!("the system mods' JavaScript: {e}"),
    };
    std::fs::write(out.join("system_js.rs"), js).expect("system_js.rs is written");
    let dts = match schema::emit::dts(&schema) {
        Ok(t) => t,
        Err(e) => panic!("the API's declarations: {e}"),
    };
    std::fs::write(out.join("longshot.d.ts"), dts).expect("longshot.d.ts is written");
    // (the names of Longshot's flag list that `get` reads, one a line: what `flagsChanged`'s `prefix` matches)
    let tsv = std::fs::read_to_string(dir.join("flag-names.tsv")).expect("game/modapi/flag-names.tsv is read");
    std::fs::write(out.join("flag_names.txt"), watched_flag_names(&tsv)).expect("flag_names.txt is written");
}

/// The names of the flag list's switches, counters and enums (the kinds `game.flags.get` reads), sorted, one a line.
fn watched_flag_names(tsv: &str) -> String {
    let mut names: Vec<&str> = tsv
        .lines()
        .filter(|l| !l.starts_with('#'))
        .skip(1)
        .filter_map(|l| {
            let mut cols = l.split('\t');
            let (name, kind) = (cols.next()?, cols.next()?);
            matches!(kind, "bool" | "int" | "uint" | "enum").then_some(name)
        })
        .collect();
    names.sort_unstable();
    names.dedup();
    let mut out = names.join("\n");
    out.push('\n');
    out
}

/// Each TypeScript module of the table's script system mods (`.ts`, `.tsx`, `.mts`; not a `.d.ts`) compiled by the
/// game's own compile (`ts_transform`, the same options and the same path in its folder, so the same JavaScript and
/// map), written under `$OUT_DIR/system_js/<mod>/` and listed as Rust: `SYSTEM_JS`, each `(k, j, code, map)` the
/// JavaScript of `SYSTEM_FILES[k][j]`. A module that does not compile is left out with a warning: the game compiles it
/// at its start, which says why.
fn precompile_system_mods(schema: &schema::Schema, leave_uncompiled: bool, out: &Path) -> Result<String, String> {
    use std::fmt::Write as _;
    let (mods, _) = schema::system_mods::read_leaving(schema, leave_uncompiled).map_err(|e| e.to_string())?;
    let folders = schema::system_mods::folders(&schema.root).map_err(|e| e.to_string())?;
    let mut o = String::from(
        "/// The script system mods' TypeScript compiled by the build: `(k, j, code, map)`, the JavaScript and source \
         map of `SYSTEM_FILES[k][j]`.\npub static SYSTEM_JS: &[(usize, usize, &str, &str)] = &[\n",
    );
    for (k, m) in mods.mods.iter().enumerate() {
        let f = folders.iter().find(|f| f.name == m.name).ok_or_else(|| format!("{}: no such folder", m.name))?;
        let files = schema::system_mods::shipped(f).map_err(|e| e.to_string())?;
        for (j, (rel, from)) in files.iter().enumerate() {
            let ts = rel.ends_with(".ts") || rel.ends_with(".tsx") || rel.ends_with(".mts");
            if !ts || rel.ends_with(".d.ts") || rel.ends_with(".d.mts") {
                continue;
            }
            let src = std::fs::read_to_string(from).map_err(|e| format!("{}: {e}", from.display()))?;
            let (code, map) = match ts_transform::transform_caught(&src, rel, rel.ends_with(".tsx")) {
                Ok(c) => c,
                Err(why) => {
                    println!("cargo::warning=system/{}: {why}: compiled by the game at its start instead", m.name);
                    continue;
                }
            };
            let dir = out.join("system_js").join(&m.name);
            let js = dir.join(format!("{rel}.js"));
            let map_file = dir.join(format!("{rel}.map"));
            if let Some(parent) = js.parent() {
                std::fs::create_dir_all(parent).map_err(|e| format!("{}: {e}", parent.display()))?;
            }
            std::fs::write(&js, code).map_err(|e| format!("{}: {e}", js.display()))?;
            std::fs::write(&map_file, map).map_err(|e| format!("{}: {e}", map_file.display()))?;
            let _ = writeln!(
                o,
                "    ({k}, {j}, include_str!({:?}), include_str!({:?})),",
                js.display().to_string(),
                map_file.display().to_string()
            );
        }
    }
    o.push_str("];\n");
    Ok(o)
}

/// Longshot's compiled shaders made current: `true` when they were (or already were), `false` when there is no pinned
/// glslang. A shader that does not compile stops the build. Two profiles' build scripts may both be here: one compiles at
/// a time (`gen_shaders::make`).
fn compile_shaders(root: &Path) -> bool {
    let Some(glslang) = gen_shaders::pinned(root) else { return false };
    if let Err(e) = gen_shaders::make(root, &glslang, &gen_shaders::Set::ALL) {
        panic!("Longshot's shaders do not compile: {e}");
    }
    true
}
