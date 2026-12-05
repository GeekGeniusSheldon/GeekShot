//! The manifest mods that bring code of their own (the unsafe tier: docs/modding/unsafe.md), as the build finds them
//! in a launcher profile: the profile's mods as the game finds them (`code_mods`, the one rule of both: folders and
//! packages in its `mods/`, its pins read from the mod store), each with its id, permissions and code files, and the
//! profile's `trust.json` that keeps each acceptance (`profile_mods`).
//!
//! The game makes the same hash of the same files (`api::loader`'s `code_status`, through `code_mods` too), so a mod is
//! taken by the build exactly when the game's Mods tab would hold it for a build: accepted as it is now, and not built
//! in yet. A mod in the emulators' layout with code in its `exefs/` is one of them (`code_mods::plain_code`). A patch
//! set (`atmosphere/exefs_patches/<name>/`, its files in the folder, no `exefs/`) is not, until `Longshot.exe mod
//! import` copies its files into a manifest mod's `exefs/`.

use crate::patches;
use std::path::{Path, PathBuf};

pub use code_mods::{CodeMod as ManifestMod, EXEFS, Place, SITES, SITES_MAX, code_hash, folder_matches, id_valid};

/// The folder of a version's game folders ([`game_folder`]).
pub const BUILDS: &str = "builds";
/// The game folder's name in [`BUILDS`] when no code mod asks for another build ([`mods_stamp`]: none).
pub const DEFAULT_BUILD: &str = "default";

/// The Mod API's stamp of the mods that need a build (code mods) in profile `profile` (its `mods/`, its pins in the
/// mod store at `store`, its profile.json's mods and its trust.json's accepted code: `profile_mods::stamp`): it names
/// the version's game folder ([`game_folder`]), and the check compares it with the one the last update recorded. None
/// when no mod's code is taken: the profile plays `builds/default`. The one rule: the builder's play and the tools'
/// reading of what the game will do (`Longshot.exe mod installed`) take it.
///
/// A mod's ExeFS patches count whether it is on or off (each mod as if a switch: `mods_stamp::stamp`), so turning a
/// patch mod on or off keeps the folder: a build puts a switch's patches in either way and the game sets them at its
/// start, and patches a build fixed in (no switch) are built again there, as the fast check finds from its record
/// (`build_driver::play::check`). A mod's code module still counts only while it is on. A mod of the emulators' layout
/// whose patches an accepted copy brings is left out whether the copy is on or off (the build takes the original only
/// while the copy is off: [`ordered`]), so turning the copy off or on keeps the folder too, and is built again there.
#[must_use]
pub fn mods_stamp(profile: &Path, store: Option<&Path>) -> Option<String> {
    Scan::read(Some(profile), store).mods_stamp()
}

/// The game folder of the version folder at `version` for the code mods' stamp `mods`: `builds/<stamp>`, or
/// `builds/default`.
#[must_use]
pub fn game_folder(version: &Path, mods: Option<&str>) -> PathBuf {
    version.join(BUILDS).join(mods.unwrap_or(DEFAULT_BUILD))
}

/// The permission a manifest mod's own sites need.
pub const HOOKS_UNSAFE: &str = "hooks.unsafe";
/// The hooks' tiers, lowest first (the mod API's `HOOK_TIERS`): each holds the ones before it. A `sites.toml` whose
/// rows only hook the game's own sites by name needs the lowest; one with sites of the mod's own needs `hooks.unsafe`.
pub const HOOK_TIERS: [&str; 3] = ["hooks.observe", "hooks.change", HOOKS_UNSAFE];

/// Whether a mod with `permissions` holds `permission` (a hooks tier by itself or a tier above it).
#[must_use]
pub fn holds(permissions: &[String], permission: &str) -> bool {
    let above = HOOK_TIERS.iter().position(|t| *t == permission).map_or(&[][..], |i| &HOOK_TIERS[i..]);
    permissions.iter().any(|p| p == permission || above.contains(&p.as_str()))
}

/// Whether manifest mod `m` is observe-only: its code taken with no acceptance (`mods_stamp::observe_only`, the game's
/// rule too).
#[must_use]
pub fn observe_only(m: &ManifestMod) -> bool {
    mods_stamp::observe_only(&m.names(), &m.permissions)
}

/// What the build knows of the player's mods in a profile: each mod its `profile.json` lists, with its switch, in its
/// order, and the accepted hashes of its `trust.json`.
#[derive(Clone, Debug, Default)]
pub struct Choices {
    /// (id, on), in the list's order.
    pub order: Vec<(String, bool)>,
    /// (id, from, accepted hash): an entry counts only for the copy whose `from` it names (`code_mods::FROM`).
    pub accepted: Vec<(String, String, String)>,
    /// Why no mod's code can be taken (a `profile.json` or trust file that cannot be read), empty when it can.
    pub broken: String,
}

impl Choices {
    /// The `profile.json` and the trust file of the profile at `profile`, read (none: no mods, nothing accepted).
    #[must_use]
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
    #[must_use]
    pub fn place(&self, id: &str) -> (usize, bool) {
        self.order.iter().position(|(i, _)| i == id).map_or((self.order.len(), true), |k| (k, self.order[k].1))
    }

    /// What the trust file accepts for the copy of `id` whose `from` is `from` (the first entry of the id, when it
    /// is of that copy).
    #[must_use]
    pub fn accepted(&self, id: &str, from: &str) -> Option<&str> {
        self.accepted.iter().find(|(i, _, _)| i == id).filter(|(_, f, _)| f == from).map(|(_, _, h)| h.as_str())
    }

    /// Whether `hash` is the one the player accepted for the copy of `id` whose `from` is `from`.
    #[must_use]
    pub fn is_accepted(&self, id: &str, from: &str, hash: &str) -> bool {
        self.accepted(id, from) == Some(hash)
    }
}

/// Every manifest mod of the profile at `profile` (none: no mods) as the game finds it (`code_mods::find`: its
/// folders and packages, its pins in the mod store at `store`), in the list's order (those it does not name after, by
/// id).
#[must_use]
pub fn ordered(profile: Option<&Path>, store: Option<&Path>, choices: &Choices) -> Vec<ManifestMod> {
    let mods = hashed(profile, store);
    kept(&mods, choices, |id| choices.place(id).1).into_iter().map(|h| h.m.clone()).collect()
}

/// A mod `code_mods::find` found, with what [`ordered`]'s rule and the stamps read of it, made once: whether it is of
/// the emulators' layout, its code's hash ([`code_hash`], none without code files) and its patches'
/// (`code_mods::patch_hash`).
struct Hashed {
    m: ManifestMod,
    plain: bool,
    code: Option<String>,
    patches: Option<String>,
}

/// Every manifest mod of the profile at `profile` (none: no mods) as the game finds it, its pins in the mod store at
/// `store`, hashed ([`Hashed`]).
fn hashed(profile: Option<&Path>, store: Option<&Path>) -> Vec<Hashed> {
    let Some(dir) = profile else { return Vec::new() };
    code_mods::find(dir, store)
        .into_iter()
        .map(|m| Hashed {
            plain: m.place == Place::Folder && !::code_mods::has_manifest(&m.path),
            code: (!m.files.is_empty()).then(|| code_hash(&m.files)),
            patches: ::code_mods::patch_hash(&m.files),
            m,
        })
        .collect()
}

/// [`ordered`]'s rule over `mods`: those it keeps, in the list's order (those it does not name after, by id). `on`
/// says whether a mod is on, for a copy that brings an original's patches.
fn kept<'a>(mods: &'a [Hashed], choices: &Choices, on: impl Fn(&str) -> bool) -> Vec<&'a Hashed> {
    // (a mod of the emulators' layout is left to a copy of its patches that brings them: one switched on whose code
    // the player accepted, as the game's `code_status` chooses. A copy off or not accepted takes nothing's place)
    let brought: Vec<&str> = mods
        .iter()
        .filter(|h| !h.plain && choices.broken.is_empty() && on(&h.m.id))
        .filter(|h| h.code.as_deref().is_some_and(|c| choices.is_accepted(&h.m.id, &h.m.from, c)))
        .filter_map(|h| h.patches.as_deref())
        .collect();
    let mut out: Vec<&Hashed> =
        mods.iter().filter(|h| !(h.plain && h.patches.as_deref().is_some_and(|p| brought.contains(&p)))).collect();
    out.sort_by(|a, b| (choices.place(&a.m.id).0, &a.m.id).cmp(&(choices.place(&b.m.id).0, &b.m.id)));
    out
}

/// The mods' stamp for the game folder's record (`mods-stamp`, the game's own compute: `api::loader`'s
/// `Loader::mods_stamp`): every manifest mod with code the build finds in the profile at `profile` ([`ordered`]), with
/// the list's order and switches, the acceptances and the switch table `switches` (`exefs_switch.txt`'s text, empty
/// for none) the build made.
#[must_use]
pub fn stamp(profile: Option<&Path>, store: Option<&Path>, switches: &str) -> mods_stamp::Stamp {
    Scan::read(profile, store).stamp(switches)
}

/// Every manifest mod with code the build finds in the profile at `profile`, as [`stamp`] hands them to `mods-stamp`,
/// each with its acceptance from the profile's trust file (`profile_mods::stamp`, build_driver::play::mods_stamp).
#[must_use]
pub fn found(profile: Option<&Path>, store: Option<&Path>) -> Vec<mods_stamp::Found> {
    Scan::read(profile, store).found()
}

fn found_of(mods: &[&Hashed], choices: &Choices) -> Vec<mods_stamp::Found> {
    mods.iter()
        .map(|h| mods_stamp::Found {
            observe_only: observe_only(&h.m),
            code_hash: h.code.clone(),
            files: h.m.names(),
            id: h.m.id.clone(),
            manifest: true,
            accepted: choices.accepted(&h.m.id, &h.m.from).map(str::to_owned),
        })
        .collect()
}

/// The mods' stamp now, for game folder `game` played with the profile at `profile`: [`stamp`] with the switch table
/// the folder's last build made. `mods_stamp::compare` of the build record's stamp with this says what needs an
/// update first (nothing: the game is up to date with the mods).
#[must_use]
pub fn current_stamp(game: &Path, profile: Option<&Path>, store: Option<&Path>) -> mods_stamp::Stamp {
    Scan::read(profile, store).current_stamp(game)
}

/// The most bytes of the switch table [`current_stamp`] reads (the game's `api::loader::switch::FILE_MAX`).
const SWITCH_TABLE_MAX: u64 = 64 << 20;

/// A profile's mods with code, found once (`code_mods::find`: their files read) and their code hashed once: what the
/// game folder's name ([`mods_stamp`]) and the stamp now ([`current_stamp`]) are both made of, so a play's fast check
/// reads the mods once for the two.
pub struct Scan {
    profile: Option<PathBuf>,
    choices: Choices,
    mods: Vec<Hashed>,
}

impl Scan {
    /// The mods of the profile at `profile` (none: no mods), its pins in the mod store at `store`.
    #[must_use]
    pub fn read(profile: Option<&Path>, store: Option<&Path>) -> Scan {
        Scan { profile: profile.map(Path::to_path_buf), choices: Choices::read(profile), mods: hashed(profile, store) }
    }

    /// [`mods_stamp`] of these mods: the game folder's name, `None` with no mod's code taken (or no profile).
    #[must_use]
    pub fn mods_stamp(&self) -> Option<String> {
        let profile = self.profile.as_deref()?;
        // (each mod as if on: a copy accepted leaves its original out whether it is on or off)
        let mods = kept(&self.mods, &self.choices, |_| true);
        let from: Vec<(String, String)> = mods.iter().map(|h| (h.m.id.clone(), h.m.from.clone())).collect();
        let every: Vec<String> = mods.iter().map(|h| h.m.id.clone()).collect();
        let layout = profile_mods::Layout::new(profile);
        let stamp = profile_mods::stamp(&layout, &found_of(&mods, &self.choices), &from, &every);
        // (a folder's name: the list's hash, short; the build record keeps the whole stamp)
        (!stamp.mods.is_empty()).then(|| stamp.hash.get(..16).unwrap_or(&stamp.hash).to_owned())
    }

    /// [`stamp`] of these mods with the switch table `switches`.
    #[must_use]
    pub fn stamp(&self, switches: &str) -> mods_stamp::Stamp {
        let switched = mods_stamp::switch_mods(switches);
        mods_stamp::stamp(
            &self.found(),
            mods_stamp::Choices {
                list: &self.choices.order,
                switches: &switched,
                broken: !self.choices.broken.is_empty(),
            },
        )
    }

    /// [`current_stamp`] of these mods for game folder `game`: [`Scan::stamp`] with its switch table.
    #[must_use]
    pub fn current_stamp(&self, game: &Path) -> mods_stamp::Stamp {
        let table = game.join(crate::switches::FILE);
        let small = std::fs::metadata(&table).is_ok_and(|m| m.len() <= SWITCH_TABLE_MAX);
        let text = if small { std::fs::read_to_string(&table).unwrap_or_default() } else { String::new() };
        self.stamp(&text)
    }

    /// [`found`] of these mods.
    fn found(&self) -> Vec<mods_stamp::Found> {
        found_of(&kept(&self.mods, &self.choices, |id| self.choices.place(id).1), &self.choices)
    }
}

/// The manifest mods in the profile at `profile`'s `mods/` folder whose ExeFS patches and code modules the build reads
/// (name, folder, on: [`patches::Mod`]), in the list's order (a pin's are `modtool::profile::store_code_mods`', a
/// package's never code): a mod's `exefs/` is taken only when its `mod.toml` asks for [`EXEFS`]
/// and the player accepted its code as it is now ([`code_hash`]: the Mods tab's warning); without both its files are
/// not read (the game holds the mod until then). Every mod left out goes to `log`, with why.
pub fn exefs_mods(profile: Option<&Path>, store: Option<&Path>, log: &mut dyn FnMut(String)) -> Vec<patches::Mod> {
    let choices = Choices::read(profile);
    let mut out = Vec::new();
    // (with the store: a mod of the emulators' layout a pinned mod holds the code of is left to that one)
    for m in ordered(profile, store, &choices) {
        if m.place != Place::Folder
            || (patches::patch_files(&m.path).is_empty() && !crate::modules::has_modules(&m.path))
        {
            continue;
        }
        if !holds(&m.permissions, EXEFS) {
            log(format!(
                "exefs: {}: its exefs patches are not applied: its mod.toml does not ask for the permission exefs",
                m.id
            ));
            continue;
        }
        let on = choices.place(&m.id).1;
        let hash = (!m.files.is_empty()).then(|| code_hash(&m.files));
        let taken =
            choices.broken.is_empty() && hash.as_deref().is_some_and(|h| choices.is_accepted(&m.id, &m.from, h));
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
        // (a mod of the emulators' layout not accepted is not built at all, not even behind a switch)
        if !taken && !::code_mods::has_manifest(&m.path) {
            continue;
        }
        out.push((m.id, m.path, on && taken));
    }
    out
}

/// The patch mods put in the load order, whichever way each was installed (`mods`: the folder mods' and then the
/// pins'): the list order of the profile at `profile`, with those that ask to load last (`mod.toml`'s
/// `"order": "last"`) behind the others. Where two patches write the same byte the later mod wins, as the game orders
/// their files.
pub fn in_load_order(mods: &mut [patches::Mod], profile: Option<&Path>) {
    let choices = Choices::read(profile);
    mods.sort_by_cached_key(|(id, dir, _)| (::code_mods::loads_last(dir), choices.place(id).0));
}

#[cfg(test)]
mod tests {
    use super::*;
    use sha2::{Digest, Sha256};

    #[test]
    fn patches_follow_the_lists_order_with_the_mods_that_load_last_behind() {
        let d = crate::nup::tests::scratch("code-mods-last");
        for (name, order) in [("rando", "order = \"last\"\n"), ("a", ""), ("b", "")] {
            std::fs::create_dir_all(d.join(name)).unwrap();
            std::fs::write(d.join(name).join("mod.toml"), format!("id = \"x/{name}\"\n{order}")).unwrap();
        }
        // (as `manifest_mods` gathers them: a folder mod before the pins, whatever the list says of the two)
        std::fs::write(
            d.join("profile.json"),
            br#"{"v":1,"mods":[{"id":"rando","on":true},{"id":"b","on":true},{"id":"a","on":true}]}"#,
        )
        .unwrap();
        let mut mods: Vec<patches::Mod> =
            ["a", "rando", "b"].iter().map(|n| ((*n).to_owned(), d.join(n), true)).collect();
        in_load_order(&mut mods, Some(&d));
        assert_eq!(mods.iter().map(|m| m.0.as_str()).collect::<Vec<_>>(), ["b", "a", "rando"]);
    }

    #[test]
    fn ids_and_places_as_the_game_reads_them() {
        assert!(id_valid("a-b/c.d_e1") && !id_valid("A/b") && !id_valid("a/b\tc") && !id_valid("a/-b"));
        assert!(folder_matches("anything", "a/b") && folder_matches("x/a/b", "a/b") && !folder_matches("x/ab", "a/b"));
    }

    #[test]
    fn the_code_hash_is_the_games() {
        let d = crate::nup::tests::scratch("code-mods");
        std::fs::create_dir_all(d.join("mods/m/exefs")).unwrap();
        std::fs::write(d.join("mods/m/mod.toml"), b"id = \"a/b\"\npermissions = [\"exefs\", \"hooks.unsafe\"]\n")
            .unwrap();
        std::fs::write(d.join("mods/m/sites.toml"), b"format = 1\n").unwrap();
        std::fs::write(d.join("mods/m/exefs/x.ips"), b"PATCHEOF").unwrap();
        let m = &ordered(Some(&d), None, &Choices::default())[0];
        assert_eq!(m.names(), ["exefs/x.ips", "sites.toml"]);
        let both = code_hash(&m.files);
        let mut h = Sha256::new();
        for (n, b) in [("exefs/x.ips", &b"PATCHEOF"[..]), ("sites.toml", b"format = 1\n")] {
            h.update(n.as_bytes());
            h.update([0]);
            h.update((b.len() as u64).to_le_bytes());
            h.update(b);
        }
        assert_eq!(both, format!("sha256:{}", build_core::key::to_hex(&h.finalize())));
        // (with its sites alone: the SHA-256 of that file, as the game hashes it)
        std::fs::write(d.join("mods/m/mod.toml"), b"id = \"a/b\"\npermissions = [\"hooks.unsafe\"]\n").unwrap();
        let m = &ordered(Some(&d), None, &Choices::default())[0];
        assert_eq!(
            code_hash(&m.files),
            format!("sha256:{}", build_core::key::to_hex(&Sha256::digest(b"format = 1\n")))
        );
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
        std::fs::write(
            d.join("trust.json"),
            br#"{"mods":[{"id":"x/two","from":"f","accepted":"sha256:1"},{"id":"x/one","accepted":"sha256:1"}]}"#,
        )
        .unwrap();
        let choices = Choices::read(Some(&d));
        assert_eq!(choices.place("x/two"), (0, false));
        assert!(choices.is_accepted("x/two", "f", "sha256:1") && !choices.is_accepted("x/one", "f", "sha256:1"));
        assert!(!choices.is_accepted("x/two", "g", "sha256:1"), "another copy of the id: not accepted");
        let ids: Vec<String> = ordered(Some(&d), None, &choices).into_iter().map(|m| m.id).collect();
        assert_eq!(
            ids,
            ["x/two", "x/one"],
            "the list's first, then by id; a misplaced folder and an emulator mod without code are none"
        );
        assert!(ordered(None, None, &Choices::read(None)).is_empty(), "no profile: no mods");
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_mod_toml_is_a_manifest_and_a_mod_json_none() {
        let d = crate::nup::tests::scratch("code-mods-toml");
        std::fs::create_dir_all(d.join("mods/t")).unwrap();
        std::fs::write(d.join("mods/t/mod.toml"), b"id = \"a/t\"\npermissions = [\"exefs\"]\n").unwrap();
        let found = ordered(Some(&d), None, &Choices::default());
        assert_eq!(
            found.iter().map(|m| (m.id.as_str(), m.permissions.clone())).collect::<Vec<_>>(),
            [("a/t", vec![EXEFS.to_owned()])]
        );
        // (a mod.json is no manifest: the game takes nothing of the folder, nor does the build)
        std::fs::remove_file(d.join("mods/t/mod.toml")).unwrap();
        std::fs::write(d.join("mods/t/mod.json"), br#"{"id":"a/t"}"#).unwrap();
        assert!(ordered(Some(&d), None, &Choices::default()).is_empty());
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_packaged_and_a_stored_mods_code_is_found_and_stamped() {
        // (B9: the builder's stamp and sites once read only folders; a package and a pin are the game's mods too)
        let d = crate::nup::tests::scratch("code-mods-package");
        let zip = code_mods::testkit::zip_stored(&[
            ("mod.toml", b"id = \"a/packed\"\npermissions = [\"hooks.unsafe\"]\n"),
            ("sites.toml", b"format = 1\n"),
        ]);
        std::fs::create_dir_all(d.join("mods")).unwrap();
        std::fs::write(d.join("mods/p.lsmod"), zip).unwrap();
        let hash = format!("sha256:{}", build_core::key::to_hex(&Sha256::digest(b"format = 1\n")));
        let from = ordered(Some(&d), None, &Choices::default())[0].from.clone();
        assert!(from.starts_with("content:sha256:"), "a package is bound to its content");
        std::fs::write(d.join("trust.json"), format!(r#"{{"mods":[{{"id":"a/packed","accepted":"{hash}"}}]}}"#))
            .unwrap();
        assert!(stamp(Some(&d), None, "").mods.is_empty(), "an entry with no from counts for nothing");
        assert!(mods_stamp(&d, None).is_none());
        std::fs::write(
            d.join("trust.json"),
            format!(r#"{{"mods":[{{"id":"a/packed","from":"{from}","accepted":"{hash}"}}]}}"#),
        )
        .unwrap();
        let s = stamp(Some(&d), None, "");
        assert_eq!(s.mods.iter().map(|e| e.id.as_str()).collect::<Vec<_>>(), ["a/packed"], "{s:?}");
        assert!(mods_stamp(&d, None).is_some(), "an accepted package: a build of its own");
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn an_emulator_mods_exefs_is_taken_once_accepted_and_a_converted_copy_replaces_it() {
        let d = crate::nup::tests::scratch("code-mods-plain");
        let put = |rel: &str, bytes: &[u8]| {
            let p = d.join(rel);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, bytes).unwrap();
        };
        put("mods/My Mod/exefs/E0.ips", b"PATCHEOF");
        put("mods/My Mod/sites.toml", b"format = 1\n");
        let take = || exefs_mods(Some(&d), None, &mut |_| {}).into_iter().map(|(n, _, on)| (n, on)).collect::<Vec<_>>();
        assert!(take().is_empty(), "not accepted: not built");
        assert!(mods_stamp(&d, None).is_none());
        let found = ordered(Some(&d), None, &Choices::default());
        assert_eq!(found[0].names(), ["exefs/E0.ips"], "its sites.toml is not its code");
        let (hash, from) = (code_hash(&found[0].files), found[0].from.clone());
        let trust = format!(r#"{{"mods":[{{"id":"local/My Mod","from":"{from}","accepted":"{hash}"}}]}}"#);
        put("trust.json", trust.as_bytes());
        assert_eq!(take(), [(String::from("local/My Mod"), true)], "accepted");
        assert!(mods_stamp(&d, None).is_some(), "a build of its own");
        put("mods/local~my-mod/mod.toml", b"id = \"local/my-mod\"\npermissions = [\"exefs\"]\n");
        put("mods/local~my-mod/exefs/E0.ips", b"PATCHEOF");
        let original = |on| (String::from("local/My Mod"), on);
        let copied = |on| (String::from("local/my-mod"), on);
        assert_eq!(take(), [original(true), copied(false)], "a copy not accepted takes nothing's place");
        // (a sites.toml the copy gained since: the same patches still, taken once the copy brings them)
        put("mods/local~my-mod/sites.toml", b"format = 1\n");
        let copy = ordered(Some(&d), None, &Choices::default()).into_iter().find(|m| m.id == "local/my-mod").unwrap();
        let both = format!(
            r#"{{"mods":[{{"id":"local/My Mod","from":"{from}","accepted":"{hash}"}},{{"id":"local/my-mod","from":"{}","accepted":"{}"}}]}}"#,
            copy.from,
            code_hash(&copy.files)
        );
        put("trust.json", both.as_bytes());
        assert_eq!(take(), [copied(true)], "the converted copy alone");
        put("profile.json", br#"{"v":1,"mods":[{"id":"local/My Mod","on":true},{"id":"local/my-mod","on":false}]}"#);
        assert_eq!(take(), [original(true), copied(false)], "the copy switched off: the original is built");
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn the_build_takes_no_file_the_acceptance_did_not_hash() {
        let d = crate::nup::tests::scratch("code-mods-unhashed");
        let put = |rel: &str, bytes: &[u8]| {
            let p = d.join(rel);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, bytes).unwrap();
        };
        put("mods/m/exefs/a.ips", b"PATCHEOF");
        put("mods/m/exefs/.pchtxt", b"@enabled");
        put("mods/m/exefs/SUBSDK9", b"x");
        put("elsewhere/b.ips", b"PATCHEOF");
        let m = d.join("mods/m");
        #[cfg(unix)]
        {
            std::os::unix::fs::symlink(d.join("elsewhere/b.ips"), m.join("exefs/b.ips")).unwrap();
            std::os::unix::fs::symlink(d.join("elsewhere/b.ips"), m.join("exefs/subsdk0")).unwrap();
        }
        assert_eq!(patches::patch_files(&m), ["a.ips"]);
        assert!(!crate::modules::has_modules(&m));
        // (a folder named mod.toml makes no manifest mod: still of the emulators' layout, not built until accepted)
        std::fs::create_dir_all(m.join("mod.toml")).unwrap();
        assert!(exefs_mods(Some(&d), None, &mut |_| {}).is_empty());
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
            exefs_mods(Some(&d), None, &mut |l| log.push(l)).into_iter().map(|(n, _, on)| (n, on)).collect::<Vec<_>>()
        };
        let mut log = Vec::new();
        assert_eq!(take(&mut log), [(String::from("a/code"), false)], "not accepted: off; an emulator mod is none");
        assert!(log.iter().any(|l| l.contains("a/bare") && l.contains("does not ask for the permission exefs")));
        assert!(log.iter().any(|l| l.contains("a/code") && l.contains("has not accepted")));
        let hash = code_hash(&[("exefs/E0.ips".to_owned(), b"PATCHEOF".to_vec())]);
        let from = code_mods::from_content(&code_mods::InTree { tree: &code_mods::Fs, dir: &d.join("mods/code") });
        let trust = format!("{{\"mods\":[{{\"id\":\"a/code\",\"from\":\"{from}\",\"accepted\":\"{hash}\"}}]}}");
        put("trust.json", trust.as_bytes());
        assert_eq!(take(&mut Vec::new()), [(String::from("a/code"), true)], "accepted");
        // (its mod.toml edited: another copy, asked again)
        put("mods/code/mod.toml", b"id = \"a/code\"\npermissions = [\"exefs\"]\n# more\n");
        assert_eq!(take(&mut Vec::new())[0], (String::from("a/code"), false), "its mod.toml changed: held again");
        put("mods/code/mod.toml", b"id = \"a/code\"\npermissions = [\"exefs\"]\n");
        // (its code changed since: held again)
        put("mods/code/exefs/E0.ips", b"PATCH\0\0\0EOF");
        assert_eq!(take(&mut Vec::new())[0], (String::from("a/code"), false), "its code changed: held again");
        // (a profile.json that cannot be read takes no mod's code)
        put("trust.json", trust.as_bytes());
        put("mods/code/exefs/E0.ips", b"PATCHEOF");
        put("profile.json", b"{");
        assert_eq!(take(&mut Vec::new()), [(String::from("a/code"), false)], "a broken list: held");
        assert!(exefs_mods(None, None, &mut |_| {}).is_empty(), "no profile: none");
        std::fs::remove_dir_all(&d).unwrap();
    }
}
