//! The manifest mods that bring code of their own (the unsafe tier: docs/modding/unsafe.md), as the build
//! finds them in a launcher profile: a folder with `mod.toml` under the profile's `mods/`, its id and permissions, its
//! code files (its `sites.toml`, and its `exefs/` patch files when it holds the permission `exefs`), the hash of them
//! the player accepts, and the profile's `trust.json` that keeps each acceptance (`profile_mods`).
//!
//! The game makes the same hash of the same files (`api::loader`'s `code_status`), so a mod is taken by the build
//! exactly when the game's Mods tab would hold it for a build: accepted as it is now, and not built in yet. Only
//! manifest mods: a mod in the emulators' layout is never read here (`Longshot.exe mod import`, [`crate::mod_layout`]),
//! nor is a package (`.lsmod`).

use crate::patches;
use sha2::{Digest, Sha256};
use std::path::{Path, PathBuf};

/// The folder of a version's game folders ([`game_folder`]).
pub const BUILDS: &str = "builds";
/// The game folder's name in [`BUILDS`] when no code mod asks for another build ([`mods_stamp`]: none).
pub const DEFAULT_BUILD: &str = "default";

/// The Mod API's stamp of the mods that need a build (code mods) in profile `profile` (its `mods/`, its profile.json's
/// mods and its trust.json's accepted code: `profile_mods::stamp`): it names the version's game folder
/// ([`game_folder`]), and the check compares it with the one the last update recorded. None when no mod's code is
/// taken: the profile plays `builds/default`. The one rule: the builder's play and the tools' reading of what the
/// game will do (`Longshot.exe mod installed`) take it.
#[must_use]
pub fn mods_stamp(profile: &Path) -> Option<String> {
    let layout = profile_mods::Layout::new(profile);
    let stamp = profile_mods::stamp(&layout, &found(Some(profile)), &[]);
    // (a folder's name: the list's hash, short; the build record keeps the whole stamp)
    (!stamp.mods.is_empty()).then(|| stamp.hash.get(..16).unwrap_or(&stamp.hash).to_owned())
}

/// The game folder of the version folder at `version` for the code mods' stamp `mods`: `builds/<stamp>`, or
/// `builds/default`.
#[must_use]
pub fn game_folder(version: &Path, mods: Option<&str>) -> PathBuf {
    version.join(BUILDS).join(mods.unwrap_or(DEFAULT_BUILD))
}

/// A mod's own hook sites, beside its `mod.toml`.
pub const SITES: &str = "sites.toml";
/// The most bytes a `mod.toml` the build reads (the game's `MANIFEST_MAX`).
pub const MANIFEST_MAX: u64 = 1 << 20;
/// The most bytes of a `sites.toml` (a larger one is not read: the game's `SITES_MAX`).
pub const SITES_MAX: u64 = 1 << 20;
/// The most bytes of one code file hashed (the game's `EXEFS_FILE_MAX`).
pub const CODE_FILE_MAX: u64 = 64 << 20;
/// The permission a manifest mod's `exefs/` patches need.
pub const EXEFS: &str = "exefs";
/// The permission a manifest mod's own sites need.
pub const HOOKS_UNSAFE: &str = "hooks.unsafe";
/// The hooks' tiers, lowest first (the mod API's `HOOK_TIERS`): each holds the ones before it. A `sites.toml` whose
/// rows only hook the game's own sites by name needs the lowest; one with sites of the mod's own needs `hooks.unsafe`.
pub const HOOK_TIERS: [&str; 3] = ["hooks.observe", "hooks.change", HOOKS_UNSAFE];

/// A manifest mod found in the mods folder.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ManifestMod {
    /// Its folder from the mods folder, `/` between.
    pub rel: String,
    /// Its folder.
    pub path: PathBuf,
    /// Its id.
    pub id: String,
    /// Its `permissions`.
    pub permissions: Vec<String>,
}

impl ManifestMod {
    /// Whether it holds `permission` (a hooks tier by itself or a tier above it).
    pub fn holds(&self, permission: &str) -> bool {
        let above = HOOK_TIERS.iter().position(|t| *t == permission).map_or(&[][..], |i| &HOOK_TIERS[i..]);
        self.permissions.iter().any(|p| p == permission || above.contains(&p.as_str()))
    }
}

/// Whether `id` is a mod's id: `owner/name`, each 1 to 64 of `a-z` and `0-9` with one of `-`, `_`, `.` between
/// them (the manifest reader's rule; one with a tab or a line break would write lines of its own into a list).
pub fn id_valid(id: &str) -> bool {
    let part = |p: &str| {
        let b = p.as_bytes();
        let alnum = |c: &u8| c.is_ascii_lowercase() || c.is_ascii_digit();
        !b.is_empty()
            && b.len() <= 64
            && alnum(&b[0])
            && alnum(&b[b.len() - 1])
            && b.iter().all(|c| alnum(c) || matches!(c, b'-' | b'_' | b'.'))
            && !b.windows(2).any(|w| !alnum(&w[0]) && !alnum(&w[1]))
    };
    matches!(id.split_once('/'), Some((o, n)) if part(o) && part(n))
}

/// (id, permissions) of the manifest in `dir` (`mod.toml`), or `None` when it is not one
/// the game reads.
pub fn manifest(dir: &Path) -> Option<(String, Vec<String>)> {
    let max = usize::try_from(MANIFEST_MAX).ok()?.checked_sub(1)?;
    let doc = mod_manifest::read(dir, max).ok()??.value().ok()?;
    let id = doc.get("id")?.as_str().filter(|i| id_valid(i))?.to_string();
    let permissions = doc
        .get("permissions")
        .and_then(serde_json::Value::as_array)
        .map(|a| a.iter().filter_map(|p| p.as_str().map(String::from)).collect())
        .unwrap_or_default();
    Some((id, permissions))
}

/// Whether a folder at `rel` may be the mod `id`: one directly in the mods folder may hold any id; one deeper sits at
/// `<owner>/<name>` of its id (the game's `folder_matches`).
pub fn folder_matches(rel: &str, id: &str) -> bool {
    if !rel.contains('/') {
        return true;
    }
    rel.len() >= id.len()
        && rel.ends_with(id)
        && (rel.len() == id.len() || rel.as_bytes()[rel.len() - id.len() - 1] == b'/')
}

/// The manifest mods' folders under `root`, up to four deep (`.`, `-`, `_` left out), as the game walks them: a
/// folder with a manifest (`mod.toml`) is a mod (nothing below it is looked at), and so is one of the
/// emulators' layout (`romfs`, `exefs`, `cheats`), which is not a manifest mod. A folder whose manifest cannot be read, or that sits where its
/// id does not say, is left out, as the game leaves it.
pub fn find(root: &Path) -> Vec<ManifestMod> {
    fn walk(d: &Path, rel: &str, depth: usize, out: &mut Vec<ManifestMod>) {
        if depth > 0 && mod_manifest::has(d) {
            if let Some((id, permissions)) = manifest(d).filter(|(id, _)| folder_matches(rel, id)) {
                out.push(ManifestMod { rel: rel.into(), path: d.into(), id, permissions });
            }
            return;
        }
        if depth > 0 && ["romfs", "exefs", "cheats"].iter().any(|p| d.join(p).is_dir()) {
            return;
        }
        if depth >= 4 {
            return;
        }
        let Ok(listing) = std::fs::read_dir(d) else { return };
        let mut names: Vec<String> = listing.flatten().map(|e| e.file_name().to_string_lossy().into_owned()).collect();
        names.sort();
        for n in names {
            if n.starts_with(['.', '-', '_']) || !d.join(&n).is_dir() {
                continue;
            }
            let sub = if rel.is_empty() { n.clone() } else { format!("{rel}/{n}") };
            walk(&d.join(&n), &sub, depth + 1, out);
        }
    }
    let mut out = Vec::new();
    if root.is_dir() {
        walk(root, "", 0, &mut out);
    }
    out
}

/// A manifest mod's code files, names from its folder in the order of their bytes: its `sites.toml`, and the
/// `.ips` and `.pchtxt` files and code modules (`subsdk0` .. `subsdk9`) of its `exefs/` folder when it holds
/// [`EXEFS`].
pub fn code_files(m: &ManifestMod) -> Vec<String> {
    let mut names = Vec::new();
    if m.path.join(SITES).is_file() {
        names.push(SITES.to_string());
    }
    if m.holds(EXEFS) {
        names.extend(patches::patch_files(&m.path).into_iter().map(|f| format!("exefs/{f}")));
        // (its code modules too: crate::modules)
        names.extend(
            crate::modules::NAMES
                .iter()
                .filter(|n| m.path.join("exefs").join(n).is_file())
                .map(|n| format!("exefs/{n}")),
        );
    }
    names.sort();
    names
}

/// The hash of a mod's code files (`files`, names from its folder), the one its acceptance keeps (`sha256:` and 64
/// hex digits): with its `sites.toml` alone, the SHA-256 of that file's bytes; with ExeFS patch files, the SHA-256
/// over each file as its name's bytes, a 0 byte, its size (8 bytes, little-endian) and its bytes. `None` for no code,
/// or a file that cannot be read or is too large.
pub fn code_hash(dir: &Path, files: &[String]) -> Option<String> {
    let read = |name: &str| -> Option<Vec<u8>> {
        let path = dir.join(name);
        let cap = if name == SITES { SITES_MAX } else { CODE_FILE_MAX };
        (std::fs::metadata(&path).ok()?.len() < cap).then(|| std::fs::read(&path).ok()).flatten()
    };
    let mut h = Sha256::new();
    match files {
        [] => return None,
        [only] if only == SITES => h.update(read(only)?),
        _ => {
            for name in files {
                let bytes = read(name)?;
                h.update(name.as_bytes());
                h.update([0]);
                h.update((bytes.len() as u64).to_le_bytes());
                h.update(&bytes);
            }
        }
    }
    Some(format!("sha256:{}", build_core::key::to_hex(&h.finalize())))
}

/// Whether manifest mod `m` with code files `files` ([`code_files`]) is observe-only: its code taken with no acceptance
/// (`mods_stamp::observe_only`, the game's rule too).
pub fn observe_only(m: &ManifestMod, files: &[String]) -> bool {
    mods_stamp::observe_only(files, &m.permissions)
}

/// What the build knows of the player's mods in a profile: each mod its `profile.json` lists, with its switch, in its
/// order, and the accepted hashes of its `trust.json`.
#[derive(Clone, Debug, Default)]
pub struct Choices {
    /// (id, on), in the list's order.
    pub order: Vec<(String, bool)>,
    /// (id, accepted hash).
    pub accepted: Vec<(String, String)>,
    /// Why no mod's code can be taken (a `profile.json` or trust file that cannot be read), empty when it can.
    pub broken: String,
}

impl Choices {
    /// The `profile.json` and the trust file of the profile at `profile`, read (none: no mods, nothing accepted).
    pub fn read(profile: Option<&Path>) -> Choices {
        let mut c = Choices::default();
        let Some(dir) = profile else { return c };
        let layout = profile_mods::Layout::new(dir);
        match profile_mods::read(&layout.file()) {
            Ok(p) => c.order = profile_mods::ProfileMods::mods(&p).into_iter().map(|m| (m.id, m.on)).collect(),
            Err(profile_mods::Error::Missing) => {}
            Err(e) => c.broken = format!("{} cannot be read ({e})", layout.file().display()),
        }
        let trust = profile_mods::trust(&layout);
        match profile_mods::read_trust(&trust) {
            Ok(a) => c.accepted = a,
            Err(e) if c.broken.is_empty() => c.broken = format!("{} is not a list ({e})", trust.display()),
            Err(_) => {}
        }
        c
    }

    /// A mod's place in the list (those it does not name after, by id) and its switch (on when not listed).
    pub fn place(&self, id: &str) -> (usize, bool) {
        self.order.iter().position(|(i, _)| i == id).map_or((self.order.len(), true), |k| (k, self.order[k].1))
    }

    /// Whether `hash` is the one the player accepted for `id`.
    pub fn is_accepted(&self, id: &str, hash: &str) -> bool {
        self.accepted.iter().any(|(i, h)| i == id && h == hash)
    }
}

/// Every manifest mod of the mods folder of the profile at `profile` (none: no mods), in the list's order (those it
/// does not name after, by id).
pub fn ordered(profile: Option<&Path>, choices: &Choices) -> Vec<ManifestMod> {
    let Some(dir) = profile else { return Vec::new() };
    let mut mods = find(&profile_mods::mods(&profile_mods::Layout::new(dir)));
    mods.sort_by(|a, b| (choices.place(&a.id).0, &a.id).cmp(&(choices.place(&b.id).0, &b.id)));
    mods
}

/// The mods' stamp for the game folder's record (`mods-stamp`, the game's own compute: `api::loader`'s
/// `Loader::mods_stamp`): every manifest mod with code the build finds in the profile at `profile` ([`ordered`]), with
/// the list's order and switches, the acceptances and the switch table `switches` (`exefs_switch.txt`'s text, empty
/// for none) the build made.
pub fn stamp(profile: Option<&Path>, switches: &str) -> mods_stamp::Stamp {
    let choices = Choices::read(profile);
    let found = found_with(profile, &choices);
    let switched = mods_stamp::switch_mods(switches);
    mods_stamp::stamp(
        &found,
        mods_stamp::Choices { list: &choices.order, switches: &switched, broken: !choices.broken.is_empty() },
    )
}

/// Every manifest mod with code the build finds in the profile at `profile`, as [`stamp`] hands them to `mods-stamp`,
/// each with its acceptance from the profile's trust file (`profile_mods::stamp`, build_driver::play::mods_stamp).
pub fn found(profile: Option<&Path>) -> Vec<mods_stamp::Found> {
    found_with(profile, &Choices::read(profile))
}

fn found_with(profile: Option<&Path>, choices: &Choices) -> Vec<mods_stamp::Found> {
    ordered(profile, choices)
        .into_iter()
        .map(|m| {
            let files = code_files(&m);
            let accepted = choices.accepted.iter().find(|(id, _)| *id == m.id).map(|(_, h)| h.clone());
            let observe_only = observe_only(&m, &files);
            mods_stamp::Found {
                id: m.id,
                manifest: true,
                code_hash: code_hash(&m.path, &files),
                files,
                accepted,
                observe_only,
            }
        })
        .collect()
}

/// The mods' stamp now, for game folder `game` played with the profile at `profile`: [`stamp`] with the switch table
/// the folder's last build made. `mods_stamp::compare` of the build record's stamp with this says what needs an
/// update first (nothing: the game is up to date with the mods).
pub fn current_stamp(game: &Path, profile: Option<&Path>) -> mods_stamp::Stamp {
    let table = game.join(crate::switches::FILE);
    let small = std::fs::metadata(&table).is_ok_and(|m| m.len() <= SWITCH_TABLE_MAX);
    let text = if small { std::fs::read_to_string(&table).unwrap_or_default() } else { String::new() };
    stamp(profile, &text)
}

/// The most bytes of the switch table [`current_stamp`] reads (the game's `api::loader::switch::FILE_MAX`).
const SWITCH_TABLE_MAX: u64 = 64 << 20;

/// The manifest mods of the profile at `profile` whose ExeFS patches and code modules the build reads (name, folder,
/// on: [`patches::Mod`]), in the list's order: a mod's `exefs/` is taken only when its `mod.toml` asks for [`EXEFS`]
/// and the player accepted its code as it is now ([`code_hash`]: the Mods tab's warning); without both its files are
/// not read (the game holds the mod until then). Every mod left out goes to `log`, with why.
pub fn exefs_mods(profile: Option<&Path>, log: &mut dyn FnMut(String)) -> Vec<patches::Mod> {
    let choices = Choices::read(profile);
    let mut out = Vec::new();
    for m in ordered(profile, &choices) {
        if patches::patch_files(&m.path).is_empty() && !crate::modules::has_modules(&m.path) {
            continue;
        }
        if !m.holds(EXEFS) {
            log(format!(
                "exefs: {}: its exefs patches are not applied: its mod.toml does not ask for the permission exefs",
                m.id
            ));
            continue;
        }
        let on = choices.place(&m.id).1;
        let hash = code_hash(&m.path, &code_files(&m));
        let taken = choices.broken.is_empty() && hash.as_deref().is_some_and(|h| choices.is_accepted(&m.id, h));
        if !taken {
            log(format!(
                "exefs: {}: its exefs patches are not applied: {}",
                m.id,
                if !choices.broken.is_empty() {
                    choices.broken.clone()
                } else if hash.is_none() {
                    "its code files cannot be read".to_string()
                } else {
                    "the player has not accepted its code as it is now (the Mods tab asks)".to_string()
                }
            ));
        }
        out.push((m.id, m.path, on && taken));
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ids_and_places_as_the_game_reads_them() {
        assert!(id_valid("a-b/c.d_e1") && !id_valid("A/b") && !id_valid("a/b\tc") && !id_valid("a/-b"));
        assert!(folder_matches("anything", "a/b") && folder_matches("x/a/b", "a/b") && !folder_matches("x/ab", "a/b"));
    }

    #[test]
    fn the_code_hash_is_the_games() {
        let d = crate::nup::tests::scratch("code-mods");
        std::fs::create_dir_all(d.join("m/exefs")).unwrap();
        std::fs::write(d.join("m/mod.toml"), b"id = \"a/b\"\npermissions = [\"exefs\", \"hooks.unsafe\"]\n").unwrap();
        std::fs::write(d.join("m/sites.toml"), b"format = 1\n").unwrap();
        std::fs::write(d.join("m/exefs/x.ips"), b"PATCHEOF").unwrap();
        let (id, permissions) = manifest(&d.join("m")).unwrap();
        let mut m = ManifestMod { rel: "m".into(), path: d.join("m"), id, permissions };
        assert_eq!(code_files(&m), ["exefs/x.ips", "sites.toml"]);
        // (with its sites alone: the SHA-256 of that file, as the game hashes it)
        m.permissions.retain(|p| p != EXEFS);
        let alone = code_hash(&m.path, &code_files(&m)).unwrap();
        assert_eq!(alone, format!("sha256:{}", build_core::key::to_hex(&Sha256::digest(b"format = 1\n"))));
        m.permissions.push(EXEFS.into());
        let both = code_hash(&m.path, &code_files(&m)).unwrap();
        let mut h = Sha256::new();
        for (n, b) in [("exefs/x.ips", &b"PATCHEOF"[..]), ("sites.toml", b"format = 1\n")] {
            h.update(n.as_bytes());
            h.update([0]);
            h.update((b.len() as u64).to_le_bytes());
            h.update(b);
        }
        assert_eq!(both, format!("sha256:{}", build_core::key::to_hex(&h.finalize())));
        assert_eq!(code_hash(&m.path, &[]), None);
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn mods_are_found_in_the_lists_order() {
        let d = crate::nup::tests::scratch("code-mods-order");
        for (dir, id) in [("mods/one", "x/one"), ("mods/x/two", "x/two"), ("mods/y/z", "x/wrong")] {
            std::fs::create_dir_all(d.join(dir)).unwrap();
            std::fs::write(d.join(dir).join("mod.toml"), format!("id = \"{id}\"\n")).unwrap();
        }
        std::fs::create_dir_all(d.join("mods/emu/exefs")).unwrap();
        std::fs::write(d.join("profile.json"), br#"{"v":1,"mods":[{"id":"x/two","on":false}]}"#).unwrap();
        std::fs::write(d.join("trust.json"), br#"{"mods":[{"id":"x/two","accepted":"sha256:1"}]}"#).unwrap();
        let choices = Choices::read(Some(&d));
        assert_eq!(choices.place("x/two"), (0, false));
        assert!(choices.is_accepted("x/two", "sha256:1") && !choices.is_accepted("x/one", "sha256:1"));
        let ids: Vec<String> = ordered(Some(&d), &choices).into_iter().map(|m| m.id).collect();
        assert_eq!(
            ids,
            ["x/two", "x/one"],
            "the list's first, then by id; a misplaced folder and an emulator mod are none"
        );
        assert!(ordered(None, &Choices::read(None)).is_empty(), "no profile: no mods");
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_mod_toml_is_a_manifest_and_a_mod_json_none() {
        let d = crate::nup::tests::scratch("code-mods-toml");
        std::fs::create_dir_all(d.join("t")).unwrap();
        std::fs::write(d.join("t/mod.toml"), b"id = \"a/t\"\npermissions = [\"exefs\"]\n").unwrap();
        assert_eq!(manifest(&d.join("t")), Some(("a/t".to_owned(), vec![EXEFS.to_owned()])));
        assert_eq!(find(&d).iter().map(|m| m.id.as_str()).collect::<Vec<_>>(), ["a/t"]);
        // (a mod.json is no manifest: the game takes nothing of the folder, nor does the build)
        std::fs::remove_file(d.join("t/mod.toml")).unwrap();
        std::fs::write(d.join("t/mod.json"), br#"{"id":"a/t"}"#).unwrap();
        assert_eq!(manifest(&d.join("t")), None);
        assert!(find(&d).is_empty());
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_manifest_mods_exefs_is_taken_under_its_permission_and_acceptance() {
        let d = crate::nup::tests::scratch("code-mods-exefs");
        let put = |rel: &str, bytes: &[u8]| {
            let p = d.join(rel);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, bytes).unwrap();
        };
        put("mods/emu/exefs/E0.ips", b"PATCHEOF");
        put("mods/code/mod.toml", b"id = \"a/code\"\npermissions = [\"exefs\"]\n");
        put("mods/code/exefs/E0.ips", b"PATCHEOF");
        put("mods/bare/mod.toml", b"id = \"a/bare\"\n");
        put("mods/bare/exefs/E0.ips", b"PATCHEOF");
        put("profile.json", br#"{"v":1,"mods":[{"id":"a/code","on":true}]}"#);
        let take = |log: &mut Vec<String>| {
            exefs_mods(Some(&d), &mut |l| log.push(l)).into_iter().map(|(n, _, on)| (n, on)).collect::<Vec<_>>()
        };
        let mut log = Vec::new();
        assert_eq!(take(&mut log), [(String::from("a/code"), false)], "not accepted: off; an emulator mod is none");
        assert!(log.iter().any(|l| l.contains("a/bare") && l.contains("does not ask for the permission exefs")));
        assert!(log.iter().any(|l| l.contains("a/code") && l.contains("has not accepted")));
        let m = ManifestMod {
            rel: "code".into(),
            path: d.join("mods/code"),
            id: "a/code".into(),
            permissions: vec![EXEFS.into()],
        };
        let hash = code_hash(&m.path, &code_files(&m)).unwrap();
        put("trust.json", format!("{{\"mods\":[{{\"id\":\"a/code\",\"accepted\":\"{hash}\"}}]}}").as_bytes());
        assert_eq!(take(&mut Vec::new()), [(String::from("a/code"), true)], "accepted");
        // (its code changed since: held again)
        put("mods/code/exefs/E0.ips", b"PATCH\0\0\0EOF");
        assert_eq!(take(&mut Vec::new())[0], (String::from("a/code"), false), "its code changed: held again");
        // (a profile.json that cannot be read takes no mod's code)
        put("trust.json", format!("{{\"mods\":[{{\"id\":\"a/code\",\"accepted\":\"{hash}\"}}]}}").as_bytes());
        put("mods/code/exefs/E0.ips", b"PATCHEOF");
        put("profile.json", b"{");
        assert_eq!(take(&mut Vec::new()), [(String::from("a/code"), false)], "a broken list: held");
        assert!(exefs_mods(None, &mut |_| {}).is_empty(), "no profile: none");
        std::fs::remove_dir_all(&d).unwrap();
    }
}
