//! Merge the immutable old release, the player's list and the proposed release by mod id.
use super::*;
use api::manifest::{Dep, DepKind};
use std::collections::{BTreeMap, BTreeSet};

/// `retry`: the release before's pins the last install could not get (`unavailable` in the pack's metadata): with no
/// entry of the player's they are not a removal, and are tried again.
fn merged(
    old: &[Member],
    new: &[Member],
    local: &Profile,
    keep: &[&str],
    retry: &[String],
    conflicts: &mut Vec<String>,
) -> Vec<Entry> {
    let mut result = Vec::new();
    for row in new {
        let mut entry = Entry::new(&row.id, &row.pin(), row.on);
        if let Some(base) =
            old.iter().find(|m| m.id == row.id).filter(|_| !(retry.contains(&row.id) && local.entry(&row.id).is_none()))
        {
            let Some(mine) = local.entry(&row.id) else { continue };
            if mine.pin() != Some(base.pin()) && mine.pin() != Some(row.pin()) {
                // A bundled mod may change in place at the same archive path.
                let changed = base.pin() != row.pin() || base.sha256 != row.sha256;
                if changed {
                    conflicts.push(row.id.clone());
                }
                if !changed || keep.contains(&row.id.as_str()) {
                    entry = mine.clone();
                }
            }
            if mine.on() != base.on {
                entry.set_on(mine.on());
            }
            if entry.pin() == mine.pin() && (row.manual().is_none() || row.sha256 == base.sha256) {
                entry.set_granted(&mine.granted());
                entry.set_pinned(mine.pinned());
            }
        } else if let Some(mine) = local.entry(&row.id) {
            // Both added this id since the last release. The choice is the entire entry,
            // including its switch. The same source pin keeps the player's grants.
            let same = mine.pin() == Some(row.pin());
            if !same || mine.on() != row.on {
                conflicts.push(row.id.clone());
            }
            if keep.contains(&row.id.as_str()) {
                entry = mine.clone();
            } else if same {
                // A source pin includes its hash. The manual file's hash is checked in apply.
                entry = mine.clone();
                entry.set_on(row.on);
            }
        }
        result.push(entry);
    }
    // Keep local additions anchored to the preceding surviving entry. A release which didn't reorder
    // its own entries leaves the player's ordering intact.
    let before: Vec<_> = old.iter().filter(|b| new.iter().any(|m| m.id == b.id)).map(|m| &m.id).collect();
    let after: Vec<_> = new.iter().filter(|b| old.iter().any(|m| m.id == b.id)).map(|m| &m.id).collect();
    if before == after {
        let mut sorted = result.iter().filter(|m| before.contains(&&m.id())).cloned().collect::<Vec<_>>();
        sorted.sort_by_key(|m| local.mods().iter().position(|e| e.id() == m.id()));
        let mut it = sorted.into_iter();
        for e in &mut result {
            if before.contains(&&e.id()) {
                *e = it.next().unwrap();
            }
        }
    }
    let mut pos = 0;
    for e in local.mods() {
        if let Some(i) = result.iter().position(|m| m.id() == e.id()) {
            pos = i + 1;
        } else if !old.iter().any(|m| m.id == e.id()) {
            result.insert(pos, e.clone());
            pos += 1;
        }
    }
    result
}

/// Check the list that will actually play, including local additions and pins. A player can
/// explicitly keep a removal or incompatible addition. The usual resolver then explains what is off.
fn reconcile(
    rows: &mut Vec<Entry>,
    release: &[Member],
    deps: &BTreeMap<String, Vec<Dep>>,
    versions: &BTreeMap<String, Version>,
    missing: &[String],
    keep: &[&str],
    conflicts: &mut Vec<String>,
) {
    let member = |id: &str| release.iter().any(|m| m.id == id);
    let mut conflict = |id: &str| {
        if !conflicts.iter().any(|s| s == id) {
            conflicts.push(id.to_owned());
        }
        !keep.contains(&id)
    };
    // A restored mod can itself need a mod removed earlier in the list.
    loop {
        let mut changed = false;
        for (i, pin) in release.iter().enumerate() {
            if rows.iter().any(|e| e.id() == pin.id) || missing.contains(&pin.id) {
                continue;
            }
            if rows.iter().any(|e| {
                e.on()
                    && member(&e.id())
                    && deps.get(&e.id()).is_some_and(|ds| ds.iter().any(|d| d.kind.needs() && d.id == pin.id))
            }) && conflict(&pin.id)
            {
                let at =
                    rows.iter().position(|e| release[i + 1..].iter().any(|m| m.id == e.id())).unwrap_or(rows.len());
                rows.insert(at, Entry::new(&pin.id, &pin.pin(), true));
                changed = true;
            }
        }
        if !changed {
            break;
        }
    }
    // Keep the files of a conflicting addition, so the player can repair or re-enable it.
    for i in 0..rows.len() {
        let id = rows[i].id();
        if member(&id) || id.starts_with("system/") || !rows[i].on() {
            continue;
        }
        let clashes = |d: &Dep| {
            let enabled = rows.iter().any(|e| e.id() == d.id && e.on());
            let matched = enabled && versions.get(&d.id).is_some_and(|v| d.takes(*v));
            !d.is_longshot()
                && !d.id.starts_with("system/")
                && (d.kind.needs() && !matched || d.kind == DepKind::Incompatible && matched)
        };
        let incompatible = deps.get(&id).is_none_or(|ds| ds.iter().any(clashes))
            || rows
                .iter()
                .filter(|e| e.on())
                .any(|e| deps.get(&e.id()).is_some_and(|ds| ds.iter().any(|d| d.id == id && clashes(d))));
        if incompatible && conflict(&id) {
            rows[i].set_on(false);
        }
    }
}

/// Keep the player's switches. Tell them when a new requirement is switched off.
fn unmet(rows: &[Entry], deps: &BTreeMap<String, Vec<Dep>>) -> Vec<String> {
    rows.iter()
        .filter(|e| !e.on())
        .map(Entry::id)
        .filter(|id| {
            rows.iter()
                .filter(|e| e.on())
                .any(|e| deps.get(&e.id()).is_some_and(|ds| ds.iter().any(|d| d.kind.needs() && d.id == *id)))
        })
        .collect()
}

/// The content hash of a mod's folder as the profile reads it (`None`: not one).
fn folder_hash(dir: &Path) -> Option<String> {
    mod_store::FolderFiles::open_with(dir, crate::files::ships).ok().map(|f| mod_store::ModFiles::hash(&f).to_owned())
}

fn has_code(files: &profile::Files, man: &ModManifest) -> bool {
    let exefs = man.lists(api::bindings::Permission::Exefs) && !matches!(files, profile::Files::Package(_));
    man.sites > 0 || files.files().files().iter().any(|file| api::loader::is_code_file(&file.path, exefs))
}

/// A mod pinned from GameBanana: its files in a folder of this op's own, fetched and checked by the pin's content hash
/// (`service::gamebanana::pinned_files`). Why not, when they can't be had (GameBanana off, the file gone, other files):
/// the mod is then missing from the pack, as one its source no longer has.
fn fetch_gamebanana(
    cx: &BuilderCx<'_>,
    m: &Member,
    g: &format::GamebananaPin,
) -> std::result::Result<service::gamebanana::Pinned, String> {
    // (no cancel to pass: a pack's install, update or reset is a command of its own, stopped with its process)
    let env = service::Env { cx, net: net::system(cx), id: 0, events: &|_| {}, cancelled: &|| false };
    service::gamebanana::pinned_files(&env, &m.id, &m.sha256, (g.mod_id, g.file, g.name.as_deref())).map_err(|e| e.text)
}

/// A GameBanana pin's fetched files (`pinned`) read: its manifest and whether it changes code. Why not, when they are
/// not the pin's mod.
fn inspect_gamebanana(
    m: &Member,
    pinned: service::gamebanana::Pinned,
) -> std::result::Result<(service::gamebanana::Pinned, ModManifest, bool), String> {
    let files = mod_store::FolderFiles::open_with(&pinned.dir, crate::files::ships).map_err(|e| e.to_string())?;
    let files = profile::Files::Folder(files);
    let man = profile::manifest_of(&files).map_err(|e| e.to_string())?;
    if man.id != m.id || man.version.to_string() != m.version {
        return Err(format!("{}: GameBanana's file holds {} {}", m.id, man.id, man.version));
    }
    let code = has_code(&files, &man);
    Ok((pinned, man, code))
}

/// The GameBanana pins' files [`prefetch`] got for an op before its locks were taken (or why not), by the whole pin
/// ([`pin_key`]): under the locks a pin found otherwise (the pack changed in between) is fetched then, never served
/// what another pin got.
#[derive(Default)]
pub(super) struct Prefetched {
    pins: BTreeMap<PinKey, std::result::Result<service::gamebanana::Pinned, String>>,
    /// (the prefetch's own pass: it fetches, and decides and writes nothing)
    only: bool,
}

/// A GameBanana pin whole: its id, version and content hash, and GameBanana's mod, file and the name a mod at the
/// file's root is converted under.
type PinKey = (String, String, String, u64, u64, Option<String>);

fn pin_key(m: &Member, g: &format::GamebananaPin) -> PinKey {
    (m.id.clone(), m.version.clone(), m.sha256.clone(), g.mod_id, g.file, g.name.clone())
}

/// What [`apply`] does: `verb` (install, update, plan or reset) of a pack from `source`, with the files `prefetched`.
pub(super) struct Op<'a> {
    pub verb: &'a str,
    pub source: &'a str,
    pub prefetched: Prefetched,
}

/// The files of the GameBanana pins [`apply`] would fetch for `verb` of the pack `p` into `folder`, fetched before the
/// op takes its locks: a slow download then keeps no other edit of the profile or the pack waiting. [`apply`] decides
/// again under its locks and fetches there only a pin this could not foresee (the pack changed in between); one
/// fetched here and no longer needed is dropped. Nothing, when the pack pins nothing from GameBanana or the pass
/// fails (the op itself then says why).
pub(super) fn prefetch(cx: &BuilderCx<'_>, dir: &Path, folder: &Path, p: &Package, a: &Args, verb: &str) -> Prefetched {
    let mut op = Op { verb, source: "", prefetched: Prefetched { only: true, ..Prefetched::default() } };
    if p.manifest.mods.iter().any(|m| m.gamebanana.is_some()) {
        let _ = run(cx, dir, folder, p, a, &mut op);
    }
    op.prefetched.only = false;
    op.prefetched
}

/// The pack's own copy of the GameBanana pin `pin`, when the release before pinned the very same (its GameBanana mod
/// and file, its content hash: a pin naming another upload is checked through GameBanana, never taken on its word),
/// its entry pins it there, and its files are the pin's (id, version, content hash): its manifest and whether it
/// changes code.
fn installed_as_pinned(
    pin: &Member,
    base: Option<&Member>,
    prior: Option<&Entry>,
    files: Option<&profile::Files>,
) -> Option<(ModManifest, bool)> {
    if !base.is_some_and(|b| b.gamebanana.is_some() && b.gamebanana == pin.gamebanana && b.sha256 == pin.sha256) {
        return None;
    }
    let files = files.filter(|_| prior.is_some_and(|e| e.pin() == Some(pin.pin())))?;
    if files.files().hash() != pin.sha256 {
        return None;
    }
    let man = profile::manifest_of(files).ok()?;
    (man.id == pin.id && man.version.to_string() == pin.version).then(|| {
        let code = has_code(files, &man);
        (man, code)
    })
}

fn obtain_member(cx: &BuilderCx<'_>, m: &Member, plan: bool) -> Result<Option<(ModManifest, bool)>> {
    let inspect = |files: profile::Files| -> Result<_> {
        let man = profile::manifest_of(&files)?;
        let code = has_code(&files, &man);
        Ok(Some((man, code)))
    };
    let entry = Entry::new(&m.id, &m.pin(), m.on);
    let files = || profile::files_of(cx, Path::new(""), &entry);
    let Some(mut s) = catalog::source(cx, m)? else {
        if m.repo.is_some() || plan {
            return Ok(None);
        }
        return Err(failed("add Longshot Mods as a source first"));
    };
    if let Ok(f) = files() {
        return inspect(f);
    }
    if matches!(
        profile::store(cx).check_pin(&m.id, &m.version, &m.sha256).map_err(failed)?,
        mod_store::PinState::OtherHash(_)
    ) {
        return Err(failed(format!("{} {} already exists with a different hash in the shared store", m.id, m.version)));
    }
    if plan {
        return Ok(None);
    }
    let env = service::Env { cx, net: net::system(cx), id: 0, events: &|_| {}, cancelled: &|| false };
    let r = if let Some(r) = catalog::release(cx, &s, m) {
        r
    } else {
        // A newly published pack can name a pin newer than the local mod listing.
        // Refresh only the accepted repository. Never substitute a newer version or hash.
        service::refresh_one(&mut s, &env)?;
        catalog::release(cx, &s, m).ok_or_else(|| failed(format!("{} {} not found at that hash", m.id, m.version)))?
    };
    service::into_store(&env, &m.id, &s, &r)?;
    inspect(files()?)
}

pub(super) fn apply(
    cx: &BuilderCx<'_>,
    dir: &Path,
    folder: &Path,
    p: &Package,
    a: &Args,
    mut op: Op<'_>,
) -> Result<Value> {
    run(cx, dir, folder, p, a, &mut op)
}

fn run(cx: &BuilderCx<'_>, dir: &Path, folder: &Path, p: &Package, a: &Args, op: &mut Op<'_>) -> Result<Value> {
    let (verb, source) = (op.verb, op.source);
    let m = &p.manifest;
    let only = op.prefetched.only;
    let plan = verb == "plan" || only;
    let reset = verb == "reset";
    let editing = folder.exists();
    let _guard = if editing && !plan { Some(profile::edit_lock(folder)?) } else { None };
    if editing && !plan {
        // Verify that we can report the resulting installation before discarding the rollback copy.
        installed(folder)?;
    }
    let local = Profile::read(folder)?;
    let mut data = if editing { metadata(folder)? } else { json!({"v":1,"name":m.name}) };
    let old = if editing {
        let previous = Manifest::parse(&read(&folder.join("release/modpack.toml"))?, false)?;
        if previous.id != m.id || !reset && versions::number(&previous.version) >= versions::number(&m.version) {
            return Err(failed("choose a newer release of this pack or install --copy"));
        }
        Some(previous)
    } else {
        None
    };
    let mut conflicts = Vec::new();
    let keep = a.values("--keep").collect::<Vec<_>>();
    let mut rows = match &old {
        Some(old) if !reset => {
            let retry: Vec<String> = data["unavailable"]
                .as_array()
                .map(|a| a.iter().filter_map(|v| v.as_str().map(str::to_owned)).collect())
                .unwrap_or_default();
            merged(&old.mods, &m.mods, &local, &keep, &retry, &mut conflicts)
        }
        _ => m.mods.iter().map(|r| Entry::new(&r.id, &r.pin(), r.on)).collect(),
    };
    let mut manifests = BTreeMap::new();
    let mut withdrawn = Vec::new();
    let mut missing = Vec::new();
    let mut review = Vec::new();
    let mut previews = BTreeMap::<String, Vec<repo::RepoMod>>::new();
    let mut dependencies = BTreeMap::new();
    let mut rebuild = false;
    let mut kept_paths = BTreeSet::new();
    let mut replaced = BTreeSet::new();
    // (the GameBanana pins' files fetched into this op's own folders, by id: copied into the pack's mods/ below)
    let mut fetched = BTreeMap::<String, service::gamebanana::Pinned>::new();
    // (the GameBanana pins whose pack copy is kept, by id: their folder in the pack, staged again where the stage has
    // it not, as a reset's empty mods/)
    let mut reused = BTreeMap::<String, PathBuf>::new();
    for pin in &m.mods {
        let mut v = json!(pin);
        let prior = local.entry(&pin.id);
        let previous_files = prior.and_then(|e| profile::files_of(cx, folder, e).ok());
        let base = old.as_ref().and_then(|m| m.mods.iter().find(|r| r.id == pin.id));
        // A manual pin records only a filename. Two independently added packages can use
        // that same name. Compare the contents before choosing which file to stage.
        if !reset
            && let Some(path) = pin.manual()
            && let Some(mine) = prior.filter(|e| e.pin() == Some(pin.pin()))
            && let Some(files) = &previous_files
            && files.files().hash() != pin.sha256
            && base.is_none_or(|b| b.sha256 != files.files().hash())
            && let Some(row) = rows.iter_mut().find(|e| e.id() == pin.id)
        {
            let unchanged = base.is_some_and(|b| b.sha256 == pin.sha256);
            if !unchanged && !conflicts.contains(&pin.id) {
                conflicts.push(pin.id.clone());
            }
            if unchanged || keep.contains(&pin.id.as_str()) {
                *row = mine.clone();
                kept_paths.insert(path.clone());
            } else {
                *row = Entry::new(&pin.id, &pin.pin(), row.on());
                replaced.insert(pin.id.clone());
            }
        }
        let selected = rows.iter().find(|e| e.id() == pin.id);
        let kept = selected.is_some_and(|e| e.pin() != Some(pin.pin()))
            || pin.manual().is_some_and(|path| kept_paths.contains(&path));
        let found = if let Some(b) = p.bundled.get(&pin.id) {
            Some((b.clone(), p.code.contains(&pin.id)))
        } else if let (Some(_), false, Some(found)) =
            (&pin.gamebanana, kept, installed_as_pinned(pin, base, prior, previous_files.as_ref()))
        {
            // (the pack's copy is the pin's already, the same pin as the release before's: kept, nothing fetched, so
            // an update that keeps the pin keeps the mod whatever GameBanana says now; staged from it below, a reset
            // included)
            if let Some(path) = pin.manual() {
                reused.insert(pin.id.clone(), folder.join(path));
            }
            Some(found)
        } else if let (Some(g), false) = (&pin.gamebanana, kept) {
            let key = pin_key(pin, g);
            let got = op.prefetched.pins.remove(&key).unwrap_or_else(|| fetch_gamebanana(cx, pin, g));
            if only {
                op.prefetched.pins.insert(key, got);
                continue;
            }
            match got.and_then(|pinned| inspect_gamebanana(pin, pinned)) {
                Ok((dir, man, code)) => {
                    fetched.insert(pin.id.clone(), dir);
                    Some((man, code))
                }
                Err(why) => {
                    v["unavailable"] = json!(why);
                    None
                }
            }
        } else if kept {
            // A local pin is used instead. Its own files are checked below. Never fetch
            // a replacement the player declined, even when both pins name the same version.
            None
        } else if only {
            continue;
        } else {
            obtain_member(cx, pin, plan)?
        };
        if only {
            continue;
        }
        let mut permissions = Vec::new();
        let mut code = false;
        let release = if pin.manual().is_none() {
            if let Some(s) = catalog::source(cx, pin)? {
                let cached = catalog::release(cx, &s, pin);
                if plan && !kept && cached.is_none() && found.is_none() {
                    if !previews.contains_key(&s.url) {
                        previews.insert(s.url.clone(), catalog::preview(cx, &s)?);
                    }
                    let r = previews[&s.url]
                        .iter()
                        .find(|m| m.id == pin.id)
                        .and_then(|m| m.releases.iter().find(|r| r.version == pin.version && r.sha256 == pin.sha256))
                        .ok_or_else(|| failed(format!("{} {} not found at that hash", pin.id, pin.version)))?;
                    Some(r.clone())
                } else {
                    cached
                }
            } else {
                None
            }
        } else {
            None
        };
        if release.as_ref().is_some_and(|r| r.withdrawn) {
            withdrawn.push(pin.id.clone());
        }
        let available = found.is_some();
        if let Some((man, files_have_code)) = found {
            p.validate_member(&man)?;
            v["optional_permissions"] =
                json!(man.optional_permissions.iter().map(ToString::to_string).collect::<Vec<_>>());
            permissions = man.all_permissions().map(|(p, _)| p.to_string()).collect();
            code = man.sites > 0 || files_have_code;
            dependencies.insert(pin.id.clone(), man.dependencies.clone());
            manifests.insert(pin.id.clone(), man);
        } else if let Some(r) = release {
            dependencies.insert(
                pin.id.clone(),
                r.dependencies.iter().filter_map(|s| api::manifest::Dep::parse(s).ok()).collect(),
            );
            permissions = r.permissions;
        } else if !kept {
            missing.push(pin.id.clone());
        }
        code |= permissions.iter().any(|s| s == "exefs" || s == "sites");
        if !kept && base.is_some_and(|r| r.sha256 != pin.sha256) {
            replaced.insert(pin.id.clone());
        }
        let changed = prior.is_none_or(|e| e.pin() != Some(pin.pin())) || replaced.contains(&pin.id);
        let previous = previous_files.and_then(|f| profile::manifest_of(&f).ok());
        let requested: Vec<_> = permissions
            .iter()
            .filter(|name| {
                !previous.as_ref().is_some_and(|m| m.all_permissions().any(|(p, _)| p.to_string() == **name))
            })
            .collect();
        v["new_permissions"] = json!(requested);
        v["code_unknown"] = json!(!available && !code);
        v["code_changed"] = json!(code && changed && !kept);
        rebuild |= code && !kept && selected.is_some_and(|e| e.on() && (changed || prior.is_some_and(|old| !old.on())));
        v["permissions"] = json!(permissions);
        v["code"] = json!(code);
        v["unsafe"] = json!(crate::tier::name(crate::tier::risk_of(&permissions)) == "unsafe");
        review.push(v);
    }
    if only {
        return Ok(Value::Null);
    }
    // (the pins this install meant to have and could not get, written down: the next update tries them again, where a
    // pin with no entry is otherwise the player's removal. One the player removed is never among them: it is in no row)
    let unavailable: Vec<&String> = missing.iter().filter(|id| rows.iter().any(|e| e.id() == **id)).collect();
    if let Some(d) = data.as_object_mut() {
        if unavailable.is_empty() {
            d.remove("unavailable");
        } else {
            d.insert("unavailable".into(), json!(unavailable));
        }
    }
    rows.retain(|e| !missing.contains(&e.id()));
    // (a mod the pack pins from GameBanana carries its origin, as one installed from there does: an export of the pack
    // pins it again, and its updates are looked for. A row the player changed and kept keeps the player's, whatever it
    // says; the installed one, richer (the file's name, its version, the mod's name), is carried when it names the
    // same file)
    for pin in &m.mods {
        let Some(g) = &pin.gamebanana else { continue };
        if pin.manual().is_some_and(|path| kept_paths.contains(&path)) {
            continue;
        }
        let same =
            |e: &Entry| crate::gamebanana::Origin::of_entry(e).filter(|o| o.mod_id == g.mod_id && o.file == g.file);
        let installed = local.entry(&pin.id).and_then(same);
        let Some(row) = rows.iter_mut().find(|e| e.id() == pin.id && e.pin() == Some(pin.pin())) else { continue };
        // (its content hash the pin's: the pack's copy was checked against it)
        let o = match same(row).or(installed) {
            Some(mine) => crate::gamebanana::Origin { sha256: pin.sha256.clone(), ..mine },
            None => crate::gamebanana::Origin {
                mod_id: g.mod_id,
                file: g.file,
                file_name: String::new(),
                version: String::new(),
                name: String::new(),
                named: g.name.clone(),
                sha256: pin.sha256.clone(),
            },
        };
        row.set_value(crate::gamebanana::KEY, serde_json::to_value(&o).ok().as_ref());
    }
    let mut versions: BTreeMap<_, _> =
        m.mods.iter().filter_map(|p| Some((p.id.clone(), versions::number(&p.version)?))).collect();
    for e in &rows {
        if !m.mods.iter().any(|pin| {
            pin.id == e.id()
                && e.pin() == Some(pin.pin())
                && !pin.manual().is_some_and(|path| kept_paths.contains(&path))
        }) && let Ok(files) = profile::files_of(cx, folder, e)
            && let Ok(man) = profile::manifest_of(&files)
        {
            versions.insert(e.id(), man.version);
            dependencies.insert(e.id(), man.dependencies);
        }
    }
    reconcile(&mut rows, &m.mods, &dependencies, &versions, &missing, &keep, &mut conflicts);
    let ids: Vec<_> = rows.iter().map(Entry::id).collect();
    let added: Vec<_> = ids.iter().filter(|id| local.entry(id).is_none()).collect();
    let removed: Vec<_> = local.mods().iter().map(Entry::id).filter(|id| !ids.contains(id)).collect();
    let moved: Vec<_> = rows
        .iter()
        .enumerate()
        .filter(|(i, e)| {
            local.entry(&e.id()).is_some_and(|prior| {
                replaced.contains(&e.id())
                    || prior.pin() != e.pin()
                    || prior.on() != e.on()
                    || local.mods().get(*i).is_none_or(|l| l.id() != e.id())
            })
        })
        .map(|(_, e)| e.id())
        .collect();
    for e in local.mods().iter().filter(|e| e.on() && (removed.contains(&e.id()) || moved.contains(&e.id()))) {
        if let Ok(files) = profile::files_of(cx, folder, e)
            && let Ok(man) = profile::manifest_of(&files)
            && has_code(&files, &man)
        {
            rebuild = true;
        }
    }
    if manifests.len() == m.mods.len() {
        versions::validate(cx, m, &manifests.into_values().collect::<Vec<_>>(), a)?;
    }
    if plan {
        let mut v = p.summary();
        v["update"] = json!(editing);
        v["mods"] = json!(review);
        v["unmet_dependencies"] = json!(unmet(&rows, &dependencies));
        v["resulting_mods"] = json!(rows.iter().map(Entry::summary).collect::<Vec<_>>());
        v["added"] = json!(added);
        v["removed"] = json!(removed);
        v["moved"] = json!(moved);
        v["conflicts"] = json!(conflicts);
        v["rebuild"] = json!(rebuild);
        v["withdrawn_mods"] = json!(withdrawn);
        v["missing"] = json!(missing);
        return Ok(v);
    }
    if !reset {
        data["origin"] = json!({"id":m.id,"version":m.version,"source":source,"sha256":p.hash});
        if !editing
            && let Ok(bytes) = read(&dir.join("profile.json"))
            && let Ok(parent) = serde_json::from_slice::<Value>(&bytes)
            && parent["version"].is_string()
        {
            data["version"] = parent["version"].clone();
        }
    }
    let mut replace = vec!["mods", "profile.json", "modpack.json"];
    let settings;
    let trust_path = folder.join(profile::TRUST_FILE);
    let update_trust = editing && trust_path.try_exists().map_err(failed)?;
    if update_trust {
        if !trust_path.symlink_metadata().map_err(failed)?.is_file() {
            return Err(failed("expected a regular trust file"));
        }
        replace.push(profile::TRUST_FILE);
    }
    // The loader discovers manual mods before source pins, and a folder wins over a
    // package. Keep a displaced copy out of the active list, but recoverable by the player.
    let mut displaced = Vec::new();
    if !reset {
        for prior in local.mods() {
            if let Some(Pin::Manual { path }) = prior.pin()
                && conflicts.contains(&prior.id())
                && (replaced.contains(&prior.id()) || !rows.iter().any(|e| e.pin() == prior.pin()))
            {
                profile::check_manual_path(&path)?;
                if folder.join(&path).try_exists().map_err(failed)? {
                    displaced.push(path);
                }
            }
        }
    }
    let backup = if reset {
        disk::reset_backup(folder, p)?
    } else if !displaced.is_empty() {
        let name = (1..=10000)
            .map(|n| format!("before-update-{n}"))
            .find(|name| folder.join(name).symlink_metadata().is_err_and(|e| e.kind() == std::io::ErrorKind::NotFound))
            .ok_or_else(|| failed("too many update backups"))?;
        Some(name)
    } else {
        None
    };
    if let Some(name) = &backup {
        replace.push(name);
    }
    if reset {
        settings = disk::reset_settings(folder)?;
        replace.push("settings/settings.toml");
        replace.extend(settings.iter().map(String::as_str));
    } else {
        replace.push("release")
    }
    disk::stage(folder, if editing { &replace } else { &[] }, |stage| {
        if update_trust {
            fs::copy(&trust_path, stage.join(profile::TRUST_FILE)).map_err(failed)?;
            let mut trust = profile::Trust::read(stage)?;
            for id in &removed {
                trust.forget(id)?;
            }
            for e in &rows {
                let id = e.id();
                if replaced.contains(&id) || local.entry(&id).is_none_or(|prior| prior.pin() != e.pin()) {
                    trust.forget(&id)?;
                }
            }
            trust.write()?;
        }
        if editing && !reset {
            disk::copy(&folder.join("mods"), &stage.join("mods"))?;
        }
        fs::create_dir_all(stage.join("mods")).map_err(failed)?;
        if let Some(path) = &backup {
            if reset {
                disk::copy(&folder.join("mods"), &stage.join(path).join("mods"))?;
            } else {
                let dest = stage.join(path);
                fs::create_dir_all(dest.join("mods")).map_err(failed)?;
                for file in &displaced {
                    fs::rename(stage.join(file), dest.join(file)).map_err(failed)?;
                }
            }
        }
        if let Some(old) = &old {
            for m in &old.mods {
                // (a GameBanana mod the release no longer pins: its folder goes, unless the player changed it)
                if m.gamebanana.is_some()
                    && let Some(path) = m.manual()
                    && !rows.iter().any(|e| e.pin() == Some(m.pin()))
                    && stage.join(&path).is_dir()
                {
                    if folder_hash(&stage.join(&path)).as_deref() != Some(m.sha256.as_str()) {
                        return Err(failed(format!(
                            "{path} was modified. Back it up and move it out of the pack before updating."
                        )));
                    }
                    fsx::remove_tree(&stage.join(&path)).map_err(failed)?;
                }
                if let Some(path) = &m.bundled
                    && !rows.iter().any(|e| e.pin() == Some(m.pin()))
                    && stage.join(path).is_file()
                {
                    if read(&stage.join(path))? != read(&folder.join("release").join(path))? {
                        return Err(failed(format!(
                            "{path} was modified. Back it up and move it out of the pack before updating."
                        )));
                    }
                    fs::remove_file(stage.join(path)).map_err(failed)?;
                }
            }
        }
        for (path, bytes) in &p.files {
            if !reset {
                fsx::write_atomic(&stage.join("release").join(path), bytes).map_err(failed)?;
            }
            if path.starts_with("mods/")
                && !kept_paths.contains(path)
                && rows.iter().any(|e| e.pin() == Some(Pin::Manual { path: path.clone() }))
            {
                let dest = stage.join(path);
                if dest.exists()
                    && read(&dest)? != *bytes
                    && read(&folder.join("release").join(path)).ok() != Some(read(&dest)?)
                {
                    return Err(failed(format!("{path} already exists")));
                }
                fsx::write_atomic(&dest, bytes).map_err(failed)?;
            }
        }
        for pin in &m.mods {
            let from = fetched.get(&pin.id).map(|p| p.dir.clone()).or_else(|| reused.get(&pin.id).cloned());
            let (Some(from), Some(path)) = (from, pin.manual()) else { continue };
            if kept_paths.contains(&path) || !rows.iter().any(|e| e.pin() == Some(pin.pin())) {
                continue;
            }
            let dest = stage.join(&path);
            let now = folder_hash(&dest);
            if now.as_deref() == Some(pin.sha256.as_str()) {
                continue;
            }
            // (over a folder of that name only when it is the release before's, as it was: never the player's own)
            let base = old.as_ref().and_then(|o| o.mods.iter().find(|r| r.id == pin.id && r.gamebanana.is_some()));
            if dest.exists() && (now.is_none() || base.is_none_or(|b| now.as_deref() != Some(b.sha256.as_str()))) {
                return Err(failed(format!("{path} already exists")));
            }
            if dest.exists() {
                fsx::remove_tree(&dest).map_err(failed)?;
            }
            disk::copy(&from, &dest)?;
            if folder_hash(&dest).as_deref() != Some(pin.sha256.as_str()) {
                return Err(failed(format!("{path}: copied as other files than its pin's")));
            }
        }
        let mut list = Profile::parse(stage, r#"{"v":1,"mods":[]}"#)?;
        for e in &rows {
            let id = e.id();
            if id.starts_with("system/") {
                // The game's built-in switches have no player files or pins.
                list.write_down(&id, None, e.on());
            } else {
                let pin = e.pin().ok_or_else(|| failed(format!("{id} is not pinned")))?;
                list.add(&id, &pin, e.on())?;
            }
            *list.entry_mut(&id).unwrap() = e.clone();
        }
        list.write()?;
        write_json(stage, &data)
    })?;
    // (the fetched copies are in the pack: this op's folders go)
    drop(fetched);
    let mut result = installed(folder)?;
    if let Some(path) = backup {
        result["backup"] = json!(folder.join(path));
    }
    result["missing"] = json!(missing);
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn member(id: &str, major: u8) -> Member {
        Member {
            id: format!("me/{id}"),
            version: format!("{major}.0.0"),
            sha256: major.to_string().repeat(64),
            on: true,
            repo: None,
            key: None,
            bundled: None,
            gamebanana: None,
        }
    }
    #[test]
    fn player_switch_order_addition_and_repin_follow_their_own_rules() {
        let old = [member("a", 1), member("b", 1), member("c", 1)];
        let new = [member("b", 2), member("a", 2), member("c", 2)];
        let mut local = Profile::parse(Path::new("."), r#"{"v":1,"mods":[]}"#).unwrap();
        for row in [member("a", 1), member("extra", 1), member("b", 3)] {
            local.add(&row.id, &row.pin(), row.id != "me/a").unwrap();
        }
        for keep in [false, true] {
            let mut conflicts = Vec::new();
            let rows = merged(&old, &new, &local, if keep { &["me/b"] } else { &[] }, &[], &mut conflicts);
            assert_eq!(rows.iter().map(Entry::id).collect::<Vec<_>>(), ["me/b", "me/a", "me/extra"]);
            assert_eq!(rows[0].pin(), Some(member("b", if keep { 3 } else { 2 }).pin()));
            assert!(!rows[1].on());
            assert_eq!(conflicts, ["me/b"]);
        }
    }
    #[test]
    fn missing_chain_and_incompatible_extra_are_choices() {
        let release = [member("a", 1), member("b", 1), member("c", 1)];
        let deps = BTreeMap::from([
            ("me/c".into(), vec![Dep::parse("me/b").unwrap()]),
            ("me/b".into(), vec![Dep::parse("me/a").unwrap()]),
            ("me/extra".into(), vec![Dep::parse("!me/c").unwrap()]),
        ]);
        let versions = BTreeMap::from([("me/c".into(), Version::new(1, 0, 0))]);
        let mut rows =
            vec![Entry::new("me/c", &release[2].pin(), true), Entry::new("me/extra", &member("extra", 1).pin(), true)];
        let mut kept = rows.clone();
        let mut conflicts = Vec::new();
        reconcile(&mut rows, &release, &deps, &versions, &[], &[], &mut conflicts);
        assert_eq!(conflicts, ["me/b", "me/a", "me/extra"]);
        assert_eq!(rows.iter().map(Entry::id).collect::<Vec<_>>(), ["me/a", "me/b", "me/c", "me/extra"]);
        assert!(!rows[3].on());
        rows[1].set_on(false);
        assert_eq!(unmet(&rows, &deps), ["me/b"]);
        reconcile(&mut kept, &release, &deps, &versions, &[], &["me/b", "me/extra"], &mut Vec::new());
        assert_eq!(kept.len(), 2);
        assert!(kept[1].on());
    }
    #[test]
    fn accepting_a_switch_change_keeps_grants_only_for_the_same_content() {
        let mut pin = member("hud", 1);
        pin.on = false;
        let mut profile = Profile::parse(Path::new("."), r#"{"v":1,"mods":[]}"#).unwrap();
        profile.add(&pin.id, &pin.pin(), true).unwrap();
        profile.entry_mut(&pin.id).unwrap().set_granted(&["state.read".to_owned()]);
        let mut conflicts = Vec::new();
        let chosen = merged(&[], std::slice::from_ref(&pin), &profile, &[], &[], &mut conflicts);
        assert_eq!(conflicts, ["me/hud"]);
        assert!(!chosen[0].on());
        assert_eq!(chosen[0].granted(), ["state.read"]);
        pin.sha256 = "b".repeat(64);
        let changed = merged(&[], &[pin], &profile, &[], &[], &mut vec![]);
        assert!(changed[0].granted().is_empty());
    }
}
