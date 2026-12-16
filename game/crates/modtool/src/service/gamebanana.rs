//! The `gamebanana*` ops: GameBanana turned on or off, browsed and searched, a mod's page, a file installed, and the
//! profile's GameBanana mods' updates ([`crate::gamebanana`] reads the site).
//!
//! An install downloads the file (at most [`DOWNLOAD_MAX`], tried again after a dropped connection, cancellable),
//! then finds the mods in it, as `mod add` and `mod import` would from the player's disk:
//!
//! - an `.lsmod` is one mod;
//! - an archive (a ZIP, RAR or 7z, read by its bytes) is unpacked ([`crate::unpack`]), and in it, four folders deep,
//!   each folder with `mod.toml` and each `.lsmod` file is a Longshot mod; when it has none, its mods in the emulators'
//!   layout are ([`crate::import::find`]), each converted as `mod import` converts one, one at the archive's root
//!   named after the GameBanana mod.
//!
//! Each is added to the profile's own `mods/` as `mod add` or `mod import` adds it (a mod of the profile's same id only
//! with `replace`), and its entry in `profile.json` gets the key `"gamebanana"` ([`Origin`]): which GameBanana mod and
//! file it came from. A mod added again from the player's own disk loses it.

use std::path::{Path, PathBuf};

use serde_json::{Value, json};

use super::{Env, ScratchDir, plan_found, present_hash};
use crate::download::DOWNLOAD_MAX;
use crate::gamebanana::{self as gb, Details, Origin, Switch};
use crate::net::Watch;
use crate::ops::{GamebananaAdopt, GamebananaInstall, GamebananaMod, GamebananaSearch, GamebananaSwitch, OpError};
use crate::profile::{self, Profile};
use crate::sources;

/// How deep in an unpacked file its Longshot mods are looked for (as an emulator mod is: `import::DEPTH`).
const DEPTH: usize = crate::import::DEPTH;

fn switch_of(env: &Env<'_, '_>) -> Switch {
    Switch::of(&env.cx.cache_dir)
}

/// `gamebanana`: `{on}`, turned on or off first when asked.
pub(crate) fn switch(a: &GamebananaSwitch, env: &Env<'_, '_>) -> Result<Value, OpError> {
    let s = switch_of(env);
    if let Some(on) = a.on {
        s.set(on)?;
        // (off: nothing of GameBanana's is kept)
        if !on {
            sweep_kept(env, std::time::Duration::ZERO);
        }
    }
    Ok(json!({"on": s.on()}))
}

fn watched<T>(env: &Env<'_, '_>, text: &str, f: impl FnOnce(&Watch<'_>) -> T) -> T {
    let progress = |done, total| env.progress(text, done, total);
    let watch = Watch { cancelled: env.cancelled, progress: &progress };
    f(&watch)
}

/// `gamebanana_search`: a page of the browse list or of a search ([`gb::search`]).
pub(crate) fn search(a: &GamebananaSearch, env: &Env<'_, '_>) -> Result<Value, OpError> {
    switch_of(env).require()?;
    watched(env, "reading GameBanana", |w| gb::search(&*env.net, &a.text, a.sort, a.page, w))
}

fn page(env: &Env<'_, '_>, id: u64) -> Result<Details, OpError> {
    watched(env, "reading GameBanana", |w| gb::details(&*env.net, id, w))
}

/// `gamebanana_details`: the mod's page ([`Details::json`]), and which of the profile's mods came from it.
pub(crate) fn details(a: &GamebananaMod, env: &Env<'_, '_>) -> Result<Value, OpError> {
    switch_of(env).require()?;
    let d = page(env, a.mod_id)?;
    let mut v = d.json();
    let installed: Vec<Value> = env
        .profile_dir()
        .ok()
        .and_then(|dir| Profile::read(&dir).ok())
        .map(|p| {
            p.mods()
                .iter()
                .filter_map(|e| {
                    Origin::of_entry(e).filter(|o| o.mod_id == d.id).map(|o| json!({"id": e.id(), "file": o.file}))
                })
                .collect()
        })
        .unwrap_or_default();
    v["installed"] = json!(installed);
    Ok(v)
}

/// What a file holds: one mod of it.
#[derive(Debug, Clone)]
enum Found {
    /// An `.lsmod`.
    Package(PathBuf),
    /// A folder with `mod.toml`.
    Folder(PathBuf),
    /// A mod in the emulators' layout, and the name it is given (none: its folder's).
    Emulator(PathBuf, Option<String>),
}

impl Found {
    fn kind(&self) -> &'static str {
        match self {
            Found::Package(_) => "package",
            Found::Folder(_) => "folder",
            Found::Emulator(..) => "import",
        }
    }

    /// The folder an emulator mod is imported from (`None`: a Longshot mod).
    fn import_src(&self) -> Option<&Path> {
        match self {
            Found::Emulator(p, _) => Some(p),
            _ => None,
        }
    }
}

/// The mods the downloaded file `path` (named `name` on GameBanana) holds, unpacked into `scratch` when it is an
/// archive. `(root_name, only_name)` name its mods in the emulators' layout: `only_name`, when given (the name a mod
/// installed from it before has), names the one it holds alone, at its root or in a folder (as `import --name` names a
/// file's one mod), or of several the one at its root; else one at its root is `root_name`, and one in a folder has
/// its folder's name.
fn contents(
    path: &Path,
    name: &str,
    (root_name, only_name): (&str, Option<&str>),
    scratch: &Path,
    cancelled: &dyn Fn() -> bool,
) -> Result<Vec<Found>, OpError> {
    let lsmod = name.rsplit_once('.').is_some_and(|(_, e)| e.eq_ignore_ascii_case("lsmod"));
    if lsmod {
        return Ok(vec![Found::Package(path.to_path_buf())]);
    }
    if crate::unpack::Format::of(path).is_none() {
        return Err(OpError::refused(format!("{name}: not a ZIP, RAR, 7z or .lsmod: no mod Longshot reads")));
    }
    let dir = crate::unpack::unpack(path, &scratch.join("unpacked"), cancelled)?;
    let mut found = Vec::new();
    longshot_mods(&dir, 0, &mut found);
    if !found.is_empty() {
        return Ok(found);
    }
    let emus = crate::import::find(&dir).map_err(|_| {
        OpError::new("not_found", format!("{name}: no mod Longshot reads (no mod.toml, .lsmod, romfs or exefs)"))
    })?;
    let only = emus.len() == 1;
    Ok(emus
        .into_iter()
        .map(|p| {
            // (one alone: the saved name wherever it sits; of several, the one at the root has it, each other its
            // folder's)
            let named = match only_name.filter(|_| only || p == dir) {
                Some(n) => Some(n.to_owned()),
                None => (p == dir).then(|| root_name.to_owned()),
            };
            Found::Emulator(p, named)
        })
        .collect())
}

/// The Longshot mods in `dir`, `depth` deep from the file's root: `dir` itself when it has `mod.toml` (nothing in it
/// looked at then), else each `.lsmod` in it and those of its folders (links and dot folders never looked in).
fn longshot_mods(dir: &Path, depth: usize, out: &mut Vec<Found>) {
    if dir.join(api::manifest::file::NAME).is_file() {
        out.push(Found::Folder(dir.to_path_buf()));
        return;
    }
    let Ok(read) = std::fs::read_dir(dir) else { return };
    let mut entries: Vec<_> = read.flatten().collect();
    entries.sort_by_key(std::fs::DirEntry::file_name);
    for e in entries {
        let name = e.file_name().to_string_lossy().into_owned();
        let Ok(t) = e.file_type() else { continue };
        if name.starts_with('.') || t.is_symlink() {
            continue;
        }
        if t.is_file() && name.rsplit_once('.').is_some_and(|(s, x)| !s.is_empty() && x.eq_ignore_ascii_case("lsmod")) {
            out.push(Found::Package(e.path()));
        } else if t.is_dir() && depth < DEPTH {
            longshot_mods(&e.path(), depth + 1, out);
        }
    }
}

/// The id of a mod found (a package's and a folder's read from their manifest, an emulator mod's made from its name).
fn id_of(f: &Found, scratch: &Path, n: usize, cancelled: &dyn Fn() -> bool) -> Result<sources::ModBundle, OpError> {
    match f {
        Found::Package(p) => sources::read_package_file(
            p,
            &scratch.join(format!("read{n}")),
            &sources::download_limits(),
            Some(DOWNLOAD_MAX),
            cancelled,
        ),
        Found::Folder(p) => sources::read_folder(p, Some(DOWNLOAD_MAX), cancelled),
        Found::Emulator(..) => unreachable!("an emulator mod is converted, not read"),
    }
}

/// One mod found with its id: a Longshot mod's bundle read, or an emulator mod's id.
struct Item {
    found: Found,
    id: String,
    bundle: Option<sources::ModBundle>,
}

fn items(found: Vec<Found>, scratch: &Path, cancelled: &dyn Fn() -> bool) -> Result<Vec<Item>, OpError> {
    let mut out = Vec::with_capacity(found.len());
    for (n, f) in found.into_iter().enumerate() {
        let (id, bundle) = match &f {
            Found::Emulator(p, name) => (crate::import::id_of(p, name.as_deref()), None),
            other => {
                let b = id_of(other, scratch, n, cancelled)?;
                (b.id.clone(), Some(b))
            }
        };
        out.push(Item { found: f, id, bundle });
    }
    Ok(out)
}

/// How long a download a plan made is kept for the install that follows it (or the next adopt of another mod of
/// the same file).
pub(crate) const KEPT_FOR: std::time::Duration = std::time::Duration::from_secs(6 * 3600);

/// Where downloads are kept between a plan and its install: `<cache>/mods/gamebanana-downloads/<file>-<size>`.
fn kept_dir(env: &Env<'_, '_>) -> PathBuf {
    env.cx.cache_dir.join("mods").join("gamebanana-downloads")
}

/// The file kept for GameBanana's file `file` (by its id and the size GameBanana lists: none when it lists none).
fn kept_path(env: &Env<'_, '_>, file: &gb::File) -> Option<PathBuf> {
    (file.size > 0).then(|| kept_dir(env).join(format!("{}-{}", file.id, file.size)))
}

/// The kept downloads older than `older` removed ([`KEPT_FOR`] as a download is read; none kept once GameBanana is
/// switched off).
pub(crate) fn sweep_kept(env: &Env<'_, '_>, older: std::time::Duration) {
    let Ok(read) = std::fs::read_dir(kept_dir(env)) else { return };
    for e in read.flatten() {
        let old =
            e.metadata().and_then(|m| m.modified()).ok().and_then(|t| t.elapsed().ok()).is_none_or(|age| age >= older);
        if old {
            let _ = std::fs::remove_file(e.path());
        }
    }
}

/// A file downloaded, read from this op's own copy (in its scratch folder, or the download itself, removed when it is
/// dropped): another op removing the kept one never takes it from under this one. `kept`: the one kept for the next.
struct Got {
    path: PathBuf,
    kept: Option<PathBuf>,
    _download: Option<crate::download::Downloaded>,
}

impl Got {
    fn path(&self) -> &Path {
        &self.path
    }

    /// The kept download removed: the install it was kept for done.
    fn done(self) {
        if let Some(k) = &self.kept {
            let _ = std::fs::remove_file(k);
        }
    }
}

/// This op's own copy of the kept download `kept`, in `scratch`: a second link to it (a copy where links can't be
/// made).
fn own_copy(kept: &Path, scratch: &Path) -> Result<PathBuf, OpError> {
    let fail = |e: std::io::Error| OpError::new("failed", format!("{}: {e}", kept.display()));
    std::fs::create_dir_all(scratch).map_err(fail)?;
    let own = build_base::fsx::temporary(&scratch.join("kept"));
    if std::fs::hard_link(kept, &own).is_err() {
        std::fs::copy(kept, &own).map_err(fail)?;
    }
    Ok(own)
}

/// The file `file` of the GameBanana mod `d` downloaded into `scratch` and its mods found (only `only` when given).
/// A download kept by an earlier op is used when it has the size GameBanana lists (a file's id names one upload, never
/// changed); with `keep`, a new one is kept for the next op ([`KEPT_FOR`]).
fn fetch(
    env: &Env<'_, '_>,
    d: &Details,
    file: &gb::File,
    names: (&str, Option<&str>),
    scratch: &Path,
    only: Option<&str>,
    keep: bool,
) -> Result<(Vec<Item>, Got), OpError> {
    if !file.installable() {
        return Err(OpError::refused(format!("{}: not a ZIP, RAR, 7z or .lsmod: no mod Longshot reads", file.name)));
    }
    sweep_kept(env, KEPT_FOR);
    let kept = kept_path(env, file);
    let ready = kept.as_ref().filter(|k| std::fs::metadata(k).is_ok_and(|m| m.is_file() && m.len() == file.size));
    let got = match ready.and_then(|k| own_copy(k, &scratch.join("download")).ok().map(|own| (k, own))) {
        Some((k, own)) => Got { path: own, kept: Some(k.clone()), _download: None },
        None => {
            let got = env.with_fetcher_in(&format!("downloading {}", file.name), scratch.join("download"), |f| {
                f.net
                    .download(&gb::download_url(file.id), DOWNLOAD_MAX, &f.scratch, f.watch)
                    .map_err(sources::net_error)
            })?;
            // (kept as a second link to this op's download: its own stays this op's)
            let kept = kept.filter(|k| {
                keep && got.size == file.size && std::fs::create_dir_all(kept_dir(env)).is_ok() && {
                    let tmp = build_base::fsx::temporary(k);
                    let linked = std::fs::hard_link(&got.path, &tmp).is_ok() || std::fs::copy(&got.path, &tmp).is_ok();
                    linked && std::fs::rename(&tmp, k).is_ok()
                }
            });
            Got { path: got.path.clone(), kept, _download: Some(got) }
        }
    };
    env.check()?;
    let found = contents(got.path(), &file.name, names, scratch, env.cancelled)?;
    let mut all = items(found, scratch, env.cancelled)?;
    if let Some(id) = only {
        let ids: Vec<String> = all.iter().map(|i| i.id.clone()).collect();
        all.retain(|i| i.id == id);
        if all.is_empty() {
            return Err(OpError::new(
                "not_found",
                format!("{} (file {} of {}) holds no mod {id}: it holds {}", file.name, file.id, d.id, ids.join(", ")),
            ));
        }
    }
    let mut seen = std::collections::BTreeSet::new();
    if let Some(twice) = all.iter().find(|i| !seen.insert(i.id.clone())) {
        return Err(OpError::refused(format!(
            "{} holds the mod {} twice: install one with its id (--mod)",
            file.name, twice.id
        )));
    }
    // (the download kept while its mods are read from it: an .lsmod is added from the downloaded file itself)
    Ok((all, got))
}

/// The name a mod in the emulators' layout at the root of a file of the GameBanana mod `d` gets from `d`'s name: at most
/// 128 bytes (a mod's name's most), cut on a character; one with no letter or digit its id can be made of (a name in
/// another script) ends in ` (gb-<mod>)`, which its id is made of: never `local/mod`, which every such one would be.
fn root_name(d: &Details) -> String {
    const MAX: usize = 128;
    let cut = |s: &str, max: usize| {
        let mut end = s.len().min(max);
        while !s.is_char_boundary(end) {
            end -= 1;
        }
        s[..end].trim_end().to_owned()
    };
    let name = cut(d.name.trim(), MAX);
    if name.chars().any(|c| c.is_ascii_alphanumeric()) {
        return name;
    }
    let tag = format!("(gb-{})", d.id);
    let name = cut(&name, MAX - tag.len() - 1);
    if name.is_empty() { tag } else { format!("{name} {tag}") }
}

/// The name the profile's mod in the emulators' layout from an upload of `file` (of the GameBanana mod `d`; the one at
/// its root, or the one it holds alone) was installed under: its origin's `named`, when its origin is that GameBanana mod and that file, or another
/// upload of it (the same name once GameBanana's suffix is taken off, [`gb::upload_name`]). It may be a name of the
/// player's (an old launcher imported it under its zip's name, then adopted it) or the mod's name before GameBanana's
/// was changed: an update then replaces it, rather than install a second copy beside it.
fn installed_root_name(p: &Profile, d: &Details, file: &gb::File) -> Option<String> {
    let upload = gb::upload_name(&file.name);
    p.mods().iter().filter_map(Origin::of_entry).find_map(|o| {
        let same = o.mod_id == d.id
            && (o.file == file.id || (!o.file_name.is_empty() && gb::upload_name(&o.file_name) == upload));
        same.then_some(o.named).flatten()
    })
}

/// `gamebanana_install`: the file downloaded and its mods installed, each with its origin; with `plan`, what it holds
/// and what each would do.
pub(crate) fn install(a: &GamebananaInstall, env: &Env<'_, '_>) -> Result<Value, OpError> {
    switch_of(env).require()?;
    let d = page(env, a.mod_id)?;
    let file = d.file(a.file)?.clone();
    let scratch = ScratchDir::new(env.place().scratch())?;
    let dir = env.profile_dir()?;
    // (the name a mod in the emulators' layout at the file's root gets: the one the profile's copy of it has, so an
    // update replaces it, else the GameBanana mod's)
    let named = installed_root_name(&Profile::read(&dir)?, &d, &file);
    // (a plan's download kept for the install that follows it, which takes it and then removes it)
    let (items, got) =
        fetch(env, &d, &file, (&root_name(&d), named.as_deref()), scratch.path(), a.id.as_deref(), a.plan)?;
    let origin_of = |it: &Item| Origin {
        mod_id: d.id,
        file: file.id,
        file_name: file.name.clone(),
        version: file.version.clone(),
        name: d.name.clone(),
        named: match &it.found {
            Found::Emulator(_, n) => n.clone(),
            _ => None,
        },
        sha256: String::new(),
    };
    // (what each would replace, checked before anything is written, and again under the profile's edit lock before
    // it is put in: super::commit)
    let checked = items
        .iter()
        .map(|it| super::replaced_by(env, &dir, &it.id, it.found.import_src()))
        .collect::<Result<Vec<_>, _>>()?;
    let head = json!({"mod": d.id, "name": d.name, "file": file.json(), "plan": a.plan});
    let finish = |mut r: Value, it: &Item| {
        r["kind"] = json!(it.found.kind());
        if let Some(b) = &it.bundle {
            r["name"] = json!(b.name);
        }
        r
    };
    if a.plan {
        // (a plan is whole or the op's error)
        let mut out = Vec::with_capacity(items.len());
        for (it, checked) in items.iter().zip(&checked) {
            env.check()?;
            let r = match (&it.found, &it.bundle) {
                // (a plan's row has the content hash the import gives: a mod pack pins it without installing it)
                (Found::Emulator(p, name), _) => plan_found(env, std::slice::from_ref(p), |_| name.clone())?
                    .as_array_mut()
                    .and_then(Vec::pop)
                    .unwrap_or(Value::Null),
                (_, Some(m)) => {
                    let same = checked.as_ref().is_some_and(|h| h.as_deref() == Some(m.sha256.as_str()));
                    json!({"id": m.id, "version": m.version, "sha256": m.sha256, "replaces": checked.is_some(),
                           "same_content": same, "code": m.code, "permissions": m.permissions})
                }
                (_, None) => unreachable!("a Longshot mod is read"),
            };
            out.push(finish(r, it));
        }
        let mut v = head;
        v["mods"] = Value::Array(out);
        return Ok(v);
    }
    // (one that would replace a mod of the profile that `replace` does not name refuses the whole file)
    let pairs: Vec<(&str, bool)> =
        items.iter().map(|i| i.id.as_str()).zip(checked.iter().map(Option::is_some)).collect();
    super::refuse_replacing(&pairs, &a.replace, false, "install")?;
    if !a.sha256.is_empty() {
        expected(&items, &a.sha256, a.id.is_none(), &file)?;
    }
    // (each mod's files written beside its place before the profile's edit lock is taken; then all put in under it,
    // each entry with its origin in one write. A failure part way through, after some were written: those are put in,
    // and the result says which failed and why in `failed`; one before any is the op's error)
    let mut prepared = Vec::with_capacity(items.len());
    let mut failed = None;
    for (it, checked) in items.into_iter().zip(checked) {
        let id = it.id.clone();
        let one = || -> Result<super::Prepared, OpError> {
            let origin = Some(origin_of(&it));
            let kind = it.found.kind();
            let mut p = match (it.found, it.bundle) {
                (Found::Emulator(src, name), _) => super::prepare_import(
                    env,
                    &dir,
                    (&src, name.as_deref()),
                    std::slice::from_ref(&src),
                    checked,
                    origin,
                )?,
                (found, Some(m)) => {
                    let keep = match &found {
                        Found::Package(p) if super::kept_as_package(p, &m) => Some(p.as_path()),
                        _ => None,
                    };
                    let name = m.name.clone();
                    let mut p = super::prepare_add(env, &dir, m, keep, checked, origin)?;
                    p.row["name"] = json!(name);
                    p
                }
                (_, None) => unreachable!("a Longshot mod is read"),
            };
            p.row["kind"] = json!(kind);
            Ok(p)
        };
        match one() {
            Ok(p) => prepared.push(p),
            Err(e) if prepared.is_empty() => return Err(e),
            Err(e) => {
                failed = Some((id, e));
                break;
            }
        }
    }
    // (the plan's hashes checked against what was written: the file may have changed since)
    if !a.sha256.is_empty()
        && let Some(p) = prepared.iter().find(|p| a.sha256.get(&p.id) != Some(&p.sha256))
    {
        return Err(changed(&file, &format!("{} is {} now", p.id, p.sha256)));
    }
    let (out, put_failed) = super::commit(env, &dir, prepared)?;
    got.done();
    drop(scratch);
    let mut v = head;
    v["mods"] = Value::Array(out);
    if let Some((id, e)) = put_failed.or(failed) {
        v["failed"] = json!({"id": id, "code": e.code, "text": e.text});
    }
    Ok(v)
}

/// `content_changed`: GameBanana's file `file` is not what the plan read (`what`).
fn changed(file: &gb::File, what: &str) -> OpError {
    OpError::new(
        "content_changed",
        format!("{} (file {}) changed on GameBanana since the plan: {what}; nothing was written", file.name, file.id),
    )
}

/// The file's mods `items` checked against the plan's ids `sha256` before anything is written: each must be one the
/// plan said, and (`all`: the whole file installed) each the plan said must be there. Their hashes are checked once
/// written.
fn expected(
    items: &[Item],
    sha256: &std::collections::BTreeMap<String, String>,
    all: bool,
    file: &gb::File,
) -> Result<(), OpError> {
    if let Some(it) = items.iter().find(|it| !sha256.contains_key(&it.id)) {
        return Err(changed(file, &format!("it holds {}, which the plan did not", it.id)));
    }
    if all && let Some(id) = sha256.keys().find(|id| !items.iter().any(|it| &it.id == *id)) {
        return Err(changed(file, &format!("it no longer holds {id}")));
    }
    Ok(())
}

/// `gamebanana_updates`: each mod of the profile from GameBanana whose file has updates there (`files`, newest first:
/// [`Details::updates_of`]), or is no longer offered (`gone`); `error` when its page could not be read.
pub(crate) fn updates(env: &Env<'_, '_>) -> Result<Value, OpError> {
    switch_of(env).require()?;
    let p = Profile::read(&env.profile_dir()?)?;
    let mut out = Vec::new();
    for e in p.mods() {
        let Some(o) = Origin::of_entry(e) else { continue };
        env.check()?;
        let row = match page(env, o.mod_id) {
            Ok(d) => {
                let (newer, gone) = d.updates_of(o.file, &o.file_name);
                if newer.is_empty() && !gone {
                    continue;
                }
                json!({"id": e.id(), "gamebanana": o, "files": newer.iter().map(|f| f.json()).collect::<Vec<_>>(),
                       "gone": gone})
            }
            Err(err) if err.code == "cancelled" => return Err(err),
            Err(err) if err.code == "not_found" => json!({"id": e.id(), "gamebanana": o, "files": [], "gone": true}),
            Err(err) => json!({"id": e.id(), "gamebanana": o, "files": [], "gone": false, "error": err.text}),
        };
        out.push(row);
    }
    Ok(Value::Array(out))
}

/// A pinned mod's files, checked: a folder of this op's own (removed when this is dropped).
pub(crate) struct Pinned {
    /// The mod's folder.
    pub dir: PathBuf,
    _scratch: ScratchDir,
}

/// The files of the mod `id` that the GameBanana pin `(mod_id, file, named)` names, checked to be `sha256`: GameBanana
/// on first, then the file found on the mod's page, downloaded for this op alone (or a plan's kept download of that file
/// read, [`fetch`]) and
/// its mod found as an install finds it, written into a folder of this op's own only when its content hash is
/// `sha256`. Nothing is shared with another op but the kept download, read through a link of its own. `refused` when
/// GameBanana is off; `not_found` when GameBanana no longer offers the file, or it holds no mod `id`; `hash_mismatch`
/// when its mod is other files.
pub(crate) fn pinned_files(
    env: &Env<'_, '_>,
    id: &str,
    sha256: &str,
    (mod_id, file_id, named): (u64, u64, Option<&str>),
) -> Result<Pinned, OpError> {
    switch_of(env).require()?;
    let d = page(env, mod_id)?;
    let file = d.file(file_id)?.clone();
    let scratch = ScratchDir::new(env.place().scratch())?;
    let (mut items, _download) = fetch(env, &d, &file, (&root_name(&d), named), scratch.path(), Some(id), false)?;
    let it = items.remove(0);
    let mismatch = |got: &str| {
        OpError::new(
            "hash_mismatch",
            format!(
                "{id} in {} (file {file_id} of GameBanana's {mod_id}) has the content hash {got}, not {sha256}",
                file.name
            ),
        )
    };
    let dir = scratch.path().join("mod");
    match (&it.found, it.bundle) {
        (Found::Emulator(p, name), _) => {
            let got = crate::import::convert(p, name.as_deref())?.write(&dir)?;
            if got != sha256 {
                return Err(mismatch(&got));
            }
        }
        (_, Some(b)) => {
            if b.sha256 != sha256 {
                return Err(mismatch(&b.sha256));
            }
            super::write_files(&b.files, &dir, sha256)?;
        }
        (_, None) => unreachable!("a Longshot mod is read"),
    }
    // (only the mod's folder kept until it is copied: the file's unpacked files go now)
    let _ = build_base::fsx::remove_tree(&scratch.path().join("unpacked"));
    Ok(Pinned { dir, _scratch: scratch })
}

#[cfg(test)]
#[path = "gamebanana_tests.rs"]
mod tests;

/// `gamebanana_adopt`: the profile's mod `id` (one of its own `mods/`) recorded as from the file `file` of the
/// GameBanana mod `mod` ([`Origin`]), once that file is downloaded and found to hold it with the same content hash:
/// a Longshot mod by its id, a mod in the emulators' layout converted as an install would (the one at the file's root
/// under the installed mod's name, or the GameBanana mod's). `not_found` when the file is not the mod's or holds no
/// such mod, `hash_mismatch` when it holds other files. The download is this op's alone (a plan's kept one read when
/// there is one), removed when it is done.
pub(crate) fn adopt(a: &GamebananaAdopt, env: &Env<'_, '_>) -> Result<Value, OpError> {
    switch_of(env).require()?;
    let dir = env.profile_dir()?;
    let entry = Profile::read(&dir)?
        .entry(&a.id)
        .cloned()
        .ok_or_else(|| OpError::new("not_found", format!("{}: no mod of that id in the profile", a.id)))?;
    if !matches!(entry.pin(), Some(profile::Pin::Manual { .. })) {
        return Err(OpError::refused(format!(
            "{}: not a mod of the profile's own mods/ (only those come from files)",
            a.id
        )));
    }
    let have = present_hash(env, &dir, &a.id)
        .flatten()
        .ok_or_else(|| OpError::new("failed", format!("{}: its files can't be read", a.id)))?;
    let installed_name =
        profile::files_of(env.cx, &dir, &entry).and_then(|f| profile::manifest_of(&f)).ok().map(|m| m.name);
    let d = page(env, a.mod_id)?;
    let file = d.files.iter().find(|f| f.id == a.file).cloned().ok_or_else(|| {
        OpError::new("not_found", format!("{}: GameBanana lists no file {} of {}", d.name, a.file, d.id))
    })?;
    let scratch = ScratchDir::new(env.place().scratch())?;
    let (items, _got) = fetch(env, &d, &file, (&root_name(&d), None), scratch.path(), None, false)?;
    // (a file's one mod in the emulators' layout, at its root or in a folder, may have been imported under a name of
    // the player's (`import --name`, the old launcher's zip name with GameBanana's suffix): tried first)
    let emulators = items.iter().filter(|it| it.found.import_src().is_some()).count();
    let mut seen = false;
    let mut named = None;
    let mut matched = false;
    'items: for it in &items {
        env.check()?;
        match (&it.found, &it.bundle) {
            (Found::Emulator(p, root), _) => {
                let mut names: Vec<Option<String>> = Vec::new();
                if (emulators == 1 || root.is_some()) && installed_name.is_some() {
                    names.push(installed_name.clone());
                }
                // (as an install names it: one at the root after the GameBanana mod, one in a folder by its folder)
                names.push(root.clone());
                names.dedup();
                for name in names {
                    let made = crate::import::convert(p, name.as_deref())?;
                    if made.id != a.id {
                        continue;
                    }
                    seen = true;
                    if made.hash()? == have {
                        (matched, named) = (true, name);
                        break 'items;
                    }
                }
            }
            (_, Some(b)) if b.id == a.id => {
                seen = true;
                if b.sha256 == have {
                    matched = true;
                    break;
                }
            }
            _ => {}
        }
    }
    if !matched {
        return Err(if seen {
            OpError::new(
                "hash_mismatch",
                format!(
                    "{} (file {} of {}) holds {} with other files than the profile's",
                    file.name, file.id, d.id, a.id
                ),
            )
        } else {
            OpError::new("not_found", format!("{} (file {} of {}) holds no mod {}", file.name, file.id, d.id, a.id))
        });
    }
    let origin = Origin {
        mod_id: d.id,
        file: file.id,
        file_name: file.name.clone(),
        version: file.version.clone(),
        name: d.name.clone(),
        named,
        sha256: have.clone(),
    };
    let v = serde_json::to_value(&origin).unwrap_or(Value::Null);
    // (under the profile's lock, the mod checked again: the same pin and files as were matched, never one replaced or
    // removed while the file downloaded. Changed is `content_changed`, which a client may try again (the mod's files
    // read anew); removed is `not_found`, as before the download)
    profile::edit(&dir, |p| {
        let Some(e) = p.entry(&a.id) else {
            return Ok(Err(OpError::new(
                "not_found",
                format!("{}: removed from the profile while its file was read", a.id),
            )));
        };
        let same = e.pin() == entry.pin()
            && profile::files_of(env.cx, &dir, e).is_ok_and(|f| f.files().hash() == have.as_str());
        if !same {
            return Ok(Err(OpError::new(
                "content_changed",
                format!("{}: its files changed while GameBanana's file was read: adopt it again", a.id),
            )));
        }
        if let Some(e) = p.entry_mut(&a.id) {
            e.set_value(gb::KEY, Some(&v));
        }
        Ok(Ok(()))
    })??;
    Ok(json!({"id": a.id, "gamebanana": v}))
}
