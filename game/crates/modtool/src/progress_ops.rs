//! `save_progress` and `save_progress_mark`: the Progress catalogue (the crate `progress`) against a save slot of the
//! profile, for the launcher's Progress page (docs/dev/reference/mod-ops.md, "A save's progress"). Not from the game: in
//! the game, `longshot/progress` evaluates the same catalogue over the live game's values.
//!
//! A mark writes the save while nothing plays the profile: its save lock (`.longshot-save-transfer.lock`, build_core's
//! SaveLock, which the builder's play holds for the game's run and the launcher for its own save changes) is taken for
//! the write, so neither the game nor a launcher transfer runs in the middle of it; the save is copied to
//! `saves/progress-backups/` first, then replaced whole through a temporary file.
//!
//! The catalogue names its placements by map, actor and rank, never by id: [`catalogue`] reads those maps'
//! placements from the player's own game files (the builder's romfs) and resolves them, as the game does at run time.

use std::collections::BTreeMap;
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use build_assets::romfs::Romfs;
use serde_json::{Value, json};

use crate::cx::BuilderCx;
use crate::ops::{OpError, SaveProgressArgs, SaveProgressMarkArgs};

/// The highest slot a profile has (`slot_00` to `slot_99`).
const SLOT_MAX: u8 = 99;

/// The largest save this reads, as the save tools' own limit.
const SAVE_MAX: u64 = 4 << 20;

fn failed(text: impl Into<String>) -> OpError {
    OpError::new("failed", text)
}

/// The shipped catalogue, its placements resolved from the player's game files. A reference the files lack leaves its
/// line never done and not markable (`progress::resolve`).
pub(crate) fn catalogue(cx: &BuilderCx<'_>) -> Result<progress::Catalogue, OpError> {
    let romfs = crate::cmd::data::open_romfs(cx).map_err(|e| failed(e.to_string()))?;
    let placements = read_placements(romfs.as_ref(), &progress::references(progress::SOURCE))?;
    progress::Catalogue::read(&progress::resolve(progress::SOURCE, &placements).text)
        .map_err(|e| failed(format!("the Progress catalogue: {e}")))
}

/// The ids of each (map, actor)'s placements in `romfs`: each map's `Banc/<folder>/<map>_Dynamic` and `_Static` files,
/// read whole as the game's catalogue reads them. A map the romfs lacks, or one it can't read, has none, and an actor
/// with a placement left out ([`content::read::PlacementQuery::whole`]) none: their lines are never done, as in the
/// game, rather than the whole op failing.
fn read_placements(romfs: &dyn Romfs, wanted: &[(String, String)]) -> Result<progress::Placements, OpError> {
    let files = romfs.files().map_err(|e| failed(format!("the game's files: {e}")))?;
    let mut decoder = crate::cmd::data::decoder(romfs).map_err(|e| failed(e.to_string()))?;
    let mut by_map: BTreeMap<&str, Vec<&str>> = BTreeMap::new();
    for (map, actors) in wanted {
        by_map.entry(map).or_default().push(actors);
    }
    let mut out = progress::Placements::new();
    for (map, actors) in by_map {
        // (a rank counts over both layers: one layer lost would move the other's placements up a rank, onto another
        // chest or key, so a map is kept only when every layer it has was read whole)
        if let Some(found) = map_placements(romfs, &files, &mut decoder, map, &actors) {
            out.extend(found.into_iter().map(|(actor, ids)| ((map.to_owned(), actor.to_owned()), ids)));
        }
    }
    Ok(out)
}

/// `actors`' placement ids in both layers of `map`, or `None` when a layer the map has can't be read or unpacked; an
/// actor a layer can't give whole (one of its placements left out, or without an id) is not in it, as the game's
/// catalogue leaves that actor out (one read per map and actor there).
fn map_placements<'a>(
    romfs: &dyn Romfs,
    files: &[String],
    decoder: &mut build_assets::zs::Decoder,
    map: &str,
    actors: &[&'a str],
) -> Option<Vec<(&'a str, Vec<u64>)>> {
    let mut found: Vec<(&str, Option<Vec<u64>>)> = actors.iter().map(|&a| (a, Some(vec![]))).collect();
    for layer in ["Dynamic", "Static"] {
        let name = format!("/{map}_{layer}.bcett.byml.zs");
        let Some(rel) = files.iter().find(|f| f.starts_with("Banc/") && f.ends_with(&name)) else { continue };
        let data = romfs.read(rel).ok()?;
        let data = decoder.unpack(&data, rel).ok()?;
        for (actor, ids) in &mut found {
            let Some(had) = ids.as_mut() else { continue };
            let q =
                content::read::PlacementQuery { layer, file: Some(rel), param: None, actor: Some(actor), whole: true };
            let (mut json, mut count) = (String::from("["), 0);
            let read = content::read::placements_json(&data, &q, &mut json, &mut count).ok().and_then(|()| {
                json.push(']');
                serde_json::from_str::<Vec<Value>>(&json)
                    .ok()?
                    .iter()
                    .map(|r| u64::from_str_radix(r["id"].as_str()?, 16).ok())
                    .collect::<Option<Vec<u64>>>()
            });
            match read {
                Some(more) => had.extend(more),
                None => *ids = None,
            }
        }
    }
    Some(found.into_iter().filter_map(|(a, ids)| Some((a, ids?))).collect())
}

// The lock remains on the pack, even when a seed places the slots in a subfolder.
fn active_saves(profile: &Path) -> Result<PathBuf, OpError> {
    let root = profile.join("saves");
    if crate::packs::parent(profile).is_none() {
        return Ok(root);
    }
    let name = match fs::read_to_string(root.join("modstore/active-profile.txt")) {
        Ok(s) if !s.is_empty() => s,
        Ok(_) => return Ok(root),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(root),
        Err(e) => return Err(failed(e.to_string())),
    };
    if name.len() > api::profiles::FOLDER_MAX
        || name.starts_with('.')
        || name.ends_with('.')
        || !name.bytes().all(|b| b.is_ascii_alphanumeric() || b"-_.+~@".contains(&b))
    {
        return Err(failed("invalid pack save profile"));
    }
    let dir = api::profiles::profiles_dir(&root).join(name);
    if !dir.symlink_metadata().is_ok_and(|m| m.is_dir()) {
        return Err(failed("missing pack save profile"));
    }
    Ok(dir)
}

/// The slot's save: `<profile>/saves/save/<uid>/slot_NN/progress.sav`, the newest when there are several uids.
pub(crate) fn save_file(profile: &Path, slot: u8) -> Result<PathBuf, OpError> {
    if slot > SLOT_MAX {
        return Err(OpError::new("bad_args", format!("slot {slot}: 0 to {SLOT_MAX}")));
    }
    let slot_dir = format!("slot_{slot:02}");
    let saves = active_saves(profile)?.join("save");
    let newest = fs::read_dir(&saves)
        .into_iter()
        .flatten()
        .flatten()
        .map(|uid| uid.path().join(&slot_dir).join("progress.sav"))
        .filter_map(|f| Some((fs::metadata(&f).ok()?.modified().ok()?, f)))
        .max_by_key(|(when, _)| *when);
    newest
        .map(|(_, f)| f)
        .ok_or_else(|| OpError::new("not_found", format!("no save in slot {slot} of {}", profile.display())))
}

/// The profile's save lock taken (nothing writes a save while it is held), the slot's save picked under it, and no
/// save journal waiting: a save read or written now is whole, and its caption is the same record's. `held_ok` (a read,
/// which writes nothing): the lock held (the game's run holds it all along), the save is picked all the same, without
/// the lock (`None`), and a journal waiting is a save being written: failed, not refused (the reader keeps what it had).
fn locked_save(
    profile: &Path,
    slot: u8,
    held_ok: bool,
) -> Result<(Option<build_base::lock::SaveLock>, PathBuf), OpError> {
    // (the lock first: the newest save is picked while nothing can write a newer one. A folder that is not there has
    // no save: a pack removed since it was found is not made again)
    let saves = build_base::lock::SaveLock::take_existing(profile).map_err(|e| match e.code() {
        build_base::lock::SAVE_FOLDER_GONE => {
            OpError::new("not_found", format!("no save in slot {slot} of {}", profile.display()))
        }
        _ => failed(e.to_string()),
    })?;
    if saves.is_none() && !held_ok {
        return Err(OpError::refused(
            "Close the game first: it is playing this profile, or the launcher is changing its saves.",
        ));
    }
    // (a save the game left half written is put back by the game from its journal at its next start, over a mark;
    // looked at before the slot: a slot's first save, still in its journal, has no file there yet)
    if pending_journal(profile) {
        return Err(match saves {
            Some(_) => OpError::refused("Start the game once and quit it: it has a save to finish first."),
            None => failed(WRITING),
        });
    }
    Ok((saves, save_file(profile, slot)?))
}

/// A read without the lock that met a save journal: the game is writing the save.
const WRITING: &str = "the game is writing this save: read it again once it is written";

/// `file` read whole: a regular file of at most `SAVE_MAX` bytes. At most one byte more is read, so a file that grows
/// after it was looked at stays bounded.
fn read_save(file: &Path) -> Result<Vec<u8>, OpError> {
    let bad = |e: std::io::Error| failed(format!("{}: {e}", file.display()));
    let not_regular = || failed(format!("{} is not a regular file", file.display()));
    // (looked at before it is opened: opening a pipe would wait for a writer)
    if !fs::metadata(file).map_err(bad)?.is_file() {
        return Err(not_regular());
    }
    let f = fs::File::open(file).map_err(bad)?;
    if !f.metadata().map_err(bad)?.is_file() {
        return Err(not_regular());
    }
    let mut d = vec![];
    f.take(SAVE_MAX + 1).read_to_end(&mut d).map_err(bad)?;
    if d.len() as u64 > SAVE_MAX {
        return Err(failed(format!("{} is larger than {SAVE_MAX} bytes", file.display())));
    }
    Ok(d)
}

/// Which save `save_progress` read: its file and its bytes, hashed (FNV-1a, 64 bits), as hex. A mark names it.
fn revision(file: &Path, d: &[u8]) -> String {
    let h = content::fnv::mix(content::fnv::mix_part(content::fnv::SEED, file.as_os_str().as_encoded_bytes()), d);
    format!("{h:016x}")
}

/// Every line of the catalogue, its texts in the language asked for (English by default, and where that language has
/// none) and its state in the slot's save.
pub(crate) fn save_progress(profile: &Path, c: &progress::Catalogue, a: &SaveProgressArgs) -> Result<Value, OpError> {
    progress_reading(profile, c, a, &read_save)
}

/// [`save_progress`], the save read by `read` (a test's, that writes beside it while it reads).
fn progress_reading(
    profile: &Path,
    c: &progress::Catalogue,
    a: &SaveProgressArgs,
    read: &dyn Fn(&Path) -> Result<Vec<u8>, OpError>,
) -> Result<Value, OpError> {
    // (the save and its caption are one record: read with the lock held, no save journal waiting. While the game plays
    // the profile, it holds the lock for its whole run: its save is read all the same, for the Progress page to follow
    // it live, without the caption, which may be another save's by then)
    let (saves, file) = locked_save(profile, a.slot, true)?;
    let d = read(&file)?;
    // (without the lock, a journal that appeared during the read: the game was writing what was read)
    if saves.is_none() && pending_journal(profile) {
        return Err(failed(WRITING));
    }
    let s = progress::Save::read(&d).ok_or_else(|| failed(format!("{} is not a save this reads", file.display())))?;
    let lang = a.language.as_deref().unwrap_or("en");
    let text = |key: &str| progress::text(lang, key).map_or_else(|| key.to_owned(), str::to_owned);
    let lines: Vec<Value> = c
        .items
        .iter()
        .map(|i| {
            let [reward_text, needs, detail] = i.parts(lang);
            json!({
                "id": i.id, "chapter": i.chapter, "place": i.place, "area": i.area, "kind": i.kind,
                "reward": progress::REWARDS[i.reward].0,
                "name": i.name(lang), "gives": reward_text, "needs": needs, "detail": detail,
                "state": i.state(&s).key(), "can_mark": i.can_mark(),
                "placements": i.placements.iter().map(|k| format!("{k:016x}")).collect::<Vec<_>>(),
                "test": i.test_text, "needs_tests": i.needs_text, "effects": i.effects,
            })
        })
        .collect();
    let places: serde_json::Map<String, Value> =
        c.places.iter().map(|k| (k.clone(), json!(text(&format!("place.{k}"))))).collect();
    // (each list in its order, each entry named: a line's `kind`, `reward` and `area` are their keys)
    let named = |keys: &mut dyn Iterator<Item = &str>, prefix: &str| {
        keys.map(|k| json!({ "key": k, "name": text(&format!("{prefix}.{k}")) })).collect::<Vec<_>>()
    };
    let mut kinds = named(&mut progress::KINDS.iter().map(|k| k.0), "kind");
    for (k, (key, _)) in kinds.iter_mut().zip(progress::KINDS) {
        k["reward_in_name"] = progress::REWARD_IN_NAME.contains(key).into();
    }
    let words: serde_json::Map<String, Value> = progress::NEEDS_WORDS
        .iter()
        .map(|w| ((*w).to_owned(), json!(text(&format!("needs.{w}")).split('|').collect::<Vec<_>>())))
        .collect();
    let stats: Vec<Value> = c
        .stat_names
        .iter()
        .map(|n| json!({ "key": n, "value": c.stats.get(n).and_then(|h| s.values.get(h)) }))
        .collect();
    // (the slot's caption, beside its save: where the save was made, for the file list; a regular file only, as the
    // save: opening a pipe would wait for a writer while the save lock is held)
    let caption = file.with_file_name("caption.sav");
    let mut head = vec![];
    let saved_area = saves
        .as_ref()
        .and_then(|_| fs::metadata(&caption).ok())
        .filter(fs::Metadata::is_file)
        .and_then(|_| fs::File::open(&caption).ok())
        .and_then(|f| f.take(progress::CAPTION_READ as u64).read_to_end(&mut head).ok())
        .and_then(|_| progress::caption_area(&head));
    Ok(json!({
        "file": file.display().to_string(),
        "revision": revision(&file, &d),
        "chapters": (0..c.chapters).map(|n| text(&format!("chapter.{n}"))).collect::<Vec<_>>(),
        "places": places,
        "areas": named(&mut progress::AREA_ORDER.iter().copied(), "place"),
        "kinds": kinds,
        "rewards": named(&mut progress::REWARDS.iter().map(|r| r.0), "reward"),
        "stats": stats,
        "words": words,
        "saved_area": saved_area,
        "lines": lines,
    }))
}

/// Line `a.line` marked done in the slot's save, the profile's save lock held throughout.
pub(crate) fn save_progress_mark(
    profile: &Path,
    c: &progress::Catalogue,
    a: &SaveProgressMarkArgs,
) -> Result<Value, OpError> {
    mark_flushing(profile, c, a, &dir_synced)
}

/// [`save_progress_mark`], its folders flushed by `flush` ([`dir_synced`]; a test's fails).
fn mark_flushing(
    profile: &Path,
    c: &progress::Catalogue,
    a: &SaveProgressMarkArgs,
    flush: &dyn Fn(&Path) -> std::io::Result<()>,
) -> Result<Value, OpError> {
    let (_, item) = c.line(&a.line).ok_or_else(|| OpError::new("bad_args", format!("no line {}", a.line)))?;
    let (_saves, file) = locked_save(profile, a.slot, false)?;
    let backups = profile.join("saves").join("progress-backups");
    let before = read_save(&file)?;
    // (another uid's slot made the newest since the read, a copy or an import, or this save written meanwhile)
    if revision(&file, &before) != a.revision {
        return Err(OpError::refused("The save changed since it was read: read it again, then mark the line."));
    }
    leftovers_removed(file.parent().unwrap_or(profile), |base| base == "progress.sav");
    leftovers_removed(&backups, backup_name);
    let after = progress::complete(&before, item).map_err(|e| OpError::refused(e.to_string()))?;
    let backup = new_backup(&backups, a.slot, &before, flush)?;
    write_marked(&file, &after)
        .map_err(|e| failed(format!("{}: {e} (the save before is kept: {})", file.display(), backup.display())))?;
    // (the save replaced: a flush of its folder that fails no longer undoes the mark, it is said beside it)
    Ok(marked(&backup, flush(file.parent().unwrap_or(profile))))
}

/// A mark's answer: its backup, and `unconfirmed`, why, when the save was replaced but its folder could not be
/// flushed ([`dir_synced`]): the slot holds the marked save (its revision is another: read it again), though a power
/// cut could still bring back the one before, kept as the backup.
fn marked(backup: &Path, flushed: std::io::Result<()>) -> Value {
    let unconfirmed = flushed.err().map(|e| {
        format!(
            "the line is marked, its folder not flushed ({e}): read the slot again; the save before is {}",
            backup.display()
        )
    });
    json!({ "backup": backup.display().to_string(), "unconfirmed": unconfirmed })
}

/// What a mark's temporary files are named after the file they become: `<name>.progress-mark.<pid>-<n>.tmp`, a name
/// of the mark's own, so a cleanup never takes another program's or the player's file.
const MARK_TEMPORARY: &str = ".progress-mark";

/// `d` written to `path` whole or not at all, as `build_base::fsx::write_atomic` writes, through a temporary file of
/// the mark's own name ([`MARK_TEMPORARY`]). Its folder is the caller's to flush ([`dir_synced`]): a backup's before
/// the save is replaced, the save's after, without undoing it.
fn write_marked(path: &Path, d: &[u8]) -> std::io::Result<()> {
    let mut name = path.file_name().unwrap_or_default().to_os_string();
    name.push(MARK_TEMPORARY);
    let tmp = build_base::fsx::temporary(&path.with_file_name(name));
    let written = (|| {
        // (create_new: a name of this call's own, never a link someone left at it followed)
        let mut f = fs::OpenOptions::new().write(true).create_new(true).open(&tmp)?;
        std::io::Write::write_all(&mut f, d)?;
        f.sync_all()
    })()
    .and_then(|()| build_base::fsx::rename(&tmp, path));
    if written.is_err() {
        let _ = fs::remove_file(&tmp);
    }
    written
}

/// `dir`'s entries flushed to the disk, so a rename into it (a backup's name, the save's) outlives a power cut: on
/// Linux and macOS a file's flush does not carry its name. Windows' NTFS logs a rename itself, and std has no handle
/// to flush a folder through there: nothing to do; nor on a file system that takes no flush of a folder (EINVAL: the
/// rename stands, a mark is not failed for it).
fn dir_synced(dir: &Path) -> std::io::Result<()> {
    #[cfg(unix)]
    match fs::File::open(dir)?.sync_all() {
        Err(e) if !matches!(e.kind(), std::io::ErrorKind::InvalidInput | std::io::ErrorKind::Unsupported) => {
            return Err(e);
        }
        _ => {}
    }
    #[cfg(not(unix))]
    let _ = dir;
    Ok(())
}

/// Whether `name` is a temporary file a mark made, its whole name: `<base>.progress-mark.<pid>-<n>.tmp`, `base` one
/// `is_base` takes.
fn mark_temporary(name: &str, is_base: impl Fn(&str) -> bool) -> bool {
    let digits = |s: &str| !s.is_empty() && s.bytes().all(|b| b.is_ascii_digit());
    name.strip_suffix(".tmp")
        .and_then(|n| n.rsplit_once(&format!("{MARK_TEMPORARY}.")))
        .and_then(|(base, run)| Some((base, run.split_once('-')?)))
        .is_some_and(|(base, (pid, n))| digits(pid) && digits(n) && is_base(base))
}

/// Whether `name` is a backup's, as [`new_backup`] names them: `<ms>-slot_NN-progress.sav`, `<ms>-slot_NN-<n>-progress.sav`.
fn backup_name(name: &str) -> bool {
    let digits = |s: &str| !s.is_empty() && s.bytes().all(|b| b.is_ascii_digit());
    let Some(head) = name.strip_suffix("-progress.sav") else { return false };
    let parts: Vec<&str> = head.split('-').collect();
    let slot = |s: &str| s.strip_prefix("slot_").is_some_and(|n| n.len() == 2 && digits(n));
    match parts[..] {
        [ms, s] => digits(ms) && slot(s),
        [ms, s, n] => digits(ms) && slot(s) && digits(n),
        _ => false,
    }
}

/// The temporary files a mark cut short left in `dir` ([`mark_temporary`] of a base `is_base` takes), removed: the
/// save lock is held, so none is another mark's under way, and a slot's copy would carry them. Nothing else is.
fn leftovers_removed(dir: &Path, is_base: impl Fn(&str) -> bool) {
    for e in fs::read_dir(dir).into_iter().flatten().flatten() {
        let n = e.file_name();
        if n.to_str().is_some_and(|n| mark_temporary(n, &is_base)) && e.file_type().is_ok_and(|t| t.is_file()) {
            let _ = fs::remove_file(e.path());
        }
    }
}

/// `d` written as a new file in `dir`, never over an earlier backup: `<ms>-slot_NN-progress.sav`, `-2`… then. The
/// name appears only once the copy is whole and flushed, with its folder and the folder's own entry (at every mark, the
/// folder made now or before), by `flush` ([`dir_synced`]): a backup's name always holds a whole save, before the save is replaced (a
/// failed write leaves nothing under it; a folder's flush that fails after it fails the mark, the save untouched, the
/// whole copy left); the save lock held by the caller means nothing else picks the same name meanwhile.
fn new_backup(
    dir: &Path,
    slot: u8,
    d: &[u8],
    flush: &dyn Fn(&Path) -> std::io::Result<()>,
) -> Result<PathBuf, OpError> {
    let why = |e: std::io::Error| failed(format!("{}: {e}", dir.display()));
    if !dir.is_dir() {
        fs::create_dir_all(dir).map_err(why)?;
    }
    // (its entry in its parent flushed at each mark, not only when made: a mark that failed at that flush left the
    // folder there, its entry maybe not on the disk)
    flush(dir.parent().unwrap_or(Path::new("."))).map_err(why)?;
    let when = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |t| t.as_millis());
    for n in 1..100 {
        let p = dir.join(if n == 1 {
            format!("{when}-slot_{slot:02}-progress.sav")
        } else {
            format!("{when}-slot_{slot:02}-{n}-progress.sav")
        });
        if fs::symlink_metadata(&p).is_err() {
            return write_marked(&p, d)
                .and_then(|()| flush(dir))
                .map(|()| p)
                .map_err(|e| failed(format!("{}: {e}", dir.display())));
        }
    }
    Err(failed("too many backups at once"))
}

/// Whether the game left a save journal to replay (`saves/save-work/*.journal`): it writes its saves through one and
/// puts them in place again from it at its next start. A `save-work` that is there but can't be read counts as one,
/// as build_core's user folder counts it, and so does an entry the listing can't read (it may be one).
fn pending_journal(profile: &Path) -> bool {
    let Ok(root) = active_saves(profile) else {
        return true;
    };
    match fs::read_dir(root.join("save-work")) {
        Ok(rd) => any_journal(rd.map(|e| e.map(|e| e.file_name()))),
        Err(e) => e.kind() != std::io::ErrorKind::NotFound,
    }
}

/// Whether a listing's names have a `.journal`, an entry the listing could not read counting as one.
fn any_journal(mut names: impl Iterator<Item = std::io::Result<std::ffi::OsString>>) -> bool {
    names.any(|n| n.map_or(true, |n| n.as_encoded_bytes().ends_with(b".journal")))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testing::Scratch;

    #[test]
    fn a_saves_revision_stays_fnv_1a() {
        assert_eq!(revision(Path::new("/s/slot.sav"), b"abc"), "987fb864cecf6fec");
    }

    /// The shipped catalogue's text, its references resolved against made-up placements (no game data).
    static TEXT: std::sync::LazyLock<String> = std::sync::LazyLock::new(|| {
        progress::resolve(progress::SOURCE, &progress::test_placements(progress::SOURCE)).text
    });
    static CATALOGUE: std::sync::LazyLock<progress::Catalogue> =
        std::sync::LazyLock::new(|| progress::Catalogue::read(&TEXT).unwrap());

    fn save_progress(profile: &Path, a: &SaveProgressArgs) -> Result<Value, OpError> {
        super::save_progress(profile, &CATALOGUE, a)
    }

    fn save_progress_mark(profile: &Path, a: &SaveProgressMarkArgs) -> Result<Value, OpError> {
        super::save_progress_mark(profile, &CATALOGUE, a)
    }

    /// A mark of the cliff chest in slot 0, of the save as it is now (its revision, as `save_progress` gives it).
    fn mark(s: &Scratch) -> SaveProgressMarkArgs {
        let file = save_file(s.path(), 0).unwrap();
        SaveProgressMarkArgs { slot: 0, line: CLIFF.to_owned(), revision: revision(&file, &fs::read(&file).unwrap()) }
    }

    #[test]
    fn progress_uses_the_active_pack_slot_and_its_journal() {
        let s = Scratch::new("pack-progress");
        let pack = s.path().join("modpacks/test");
        s.write("modpacks/test/modpack.json", "{}");
        s.write("modpacks/test/saves/save/u/slot_00/progress.sav", "base");
        s.write("modpacks/test/saves/modstore/active-profile.txt", "a~rando@seed");
        let selected = s.write("modpacks/test/saves/save/.profiles/a~rando@seed/save/u/slot_00/progress.sav", "seed");
        assert_eq!(save_file(&pack, 0).unwrap(), selected);
        s.write("modpacks/test/saves/save/.profiles/a~rando@seed/save-work/run.journal", "pending");
        assert!(pending_journal(&pack));
        s.write("modpacks/test/saves/modstore/active-profile.txt", "../other");
        assert!(save_file(&pack, 0).is_err());
        // (a Progress read that found the pack before its removal and reads after it: no save, the folder not made
        // again)
        fs::remove_dir_all(&pack).unwrap();
        assert_eq!(save_progress(&pack, &read(0, None)).unwrap_err().code, "not_found");
        assert!(!pack.exists(), "a removed pack's folder made again");
    }

    /// Every flag and enum value the catalogue names, at 0: a save that has a place for whatever a line writes.
    fn every_value() -> Vec<(u32, u32)> {
        let text = TEXT.as_str();
        let mut seen = std::collections::BTreeSet::new();
        for l in text.lines().filter(|l| !l.starts_with('#')) {
            let col: Vec<&str> = l.split('\t').collect();
            for c in [6, 7, 8].into_iter().filter_map(|i| col.get(i)) {
                for t in c.split([' ', '/', ';', '|', ',', ':', '=']) {
                    if !t.is_empty() && !t.bytes().all(|b| b.is_ascii_digit()) {
                        seen.insert(progress::hash(t.as_bytes()));
                    }
                }
            }
        }
        seen.into_iter().map(|h| (h, 0)).collect()
    }

    /// The Piece of Heart in the cliff's chest (Gerudo Valley), by its id.
    const CLIFF: &str = "heart.gerudo_valley.cliff_chest";

    fn index(id: &str) -> usize {
        CATALOGUE.line(id).expect(id).0
    }

    fn read(slot: u8, language: Option<&str>) -> SaveProgressArgs {
        SaveProgressArgs { slot, language: language.map(str::to_owned) }
    }

    #[test]
    fn a_slot_reads_from_the_newest_save_and_a_slot_without_one_is_not_found() {
        let s = Scratch::new("progress-read");
        // (the cliff chest's flag, as resolved: IsTreasureBoxOpen.<its made-up placement id>)
        let chest_id = CATALOGUE.items[index(CLIFF)].placements[0];
        let chest_flag = format!("IsTreasureBoxOpen.{chest_id}");
        let chest = progress::hash(chest_flag.as_bytes());
        let max_life = progress::hash(b"PlayerStatus.MaxLife");
        // (the newer one written first, and the dates set: the newest is by date, not by when it was made)
        let new =
            s.write("saves/save/new/slot_01/progress.sav", progress::blank_save(&[(chest, 1), (max_life, 12)], &[]));
        let old = s.write("saves/save/old/slot_01/progress.sav", progress::blank_save(&[(chest, 0)], &[]));
        for (f, secs) in [(&old, 1_000_000), (&new, 2_000_000)] {
            let t = std::time::SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(secs);
            fs::File::options().write(true).open(f).unwrap().set_modified(t).unwrap();
        }
        let r = save_progress(s.path(), &read(1, None)).unwrap();
        assert!(r["file"].as_str().unwrap().contains("new"));
        let lines = r["lines"].as_array().unwrap();
        assert_eq!(lines.len(), CATALOGUE.items.len());
        let cliff = &lines[index(CLIFF)];
        assert_eq!((cliff["id"].as_str(), cliff["state"].as_str()), (Some(CLIFF), Some("done")));
        assert_eq!(cliff["name"], "Cliff Chest", "English by default");
        let fr = save_progress(s.path(), &read(1, Some("fr"))).unwrap();
        assert_eq!(fr["lines"][index(CLIFF)]["name"], "Le coffre de la falaise");
        assert_eq!(fr["places"]["Story"], "Histoire");
        // the kinds and rewards in their order, named in the language asked
        let keys =
            |r: &Value, list: &str| r[list].as_array().unwrap().iter().map(|k| k["key"].clone()).collect::<Vec<_>>();
        assert_eq!(keys(&r, "kinds").len(), progress::KINDS.len());
        assert_eq!(keys(&r, "kinds")[0], "story");
        assert_eq!(keys(&r, "rewards").last().unwrap(), "other");
        assert_eq!(keys(&fr, "rewards"), keys(&r, "rewards"));
        assert_eq!(r["kinds"][4], json!({ "key": "chest", "name": "Chests", "reward_in_name": false }));
        assert_eq!(r["kinds"][5]["reward_in_name"], true);
        assert_eq!(r["rewards"][7]["name"], "Everything else");
        assert_eq!(
            (fr["kinds"][4]["name"].as_str(), fr["rewards"][7]["name"].as_str()),
            (Some("Coffres"), Some("Tout le reste"))
        );
        // the areas in story order, the totals' values in this save, the needs' words, each line's test
        assert_eq!(keys(&r, "areas").len(), progress::AREA_ORDER.len());
        assert_eq!(r["areas"][0], json!({ "key": "KokiriForest", "name": r["places"]["KokiriForest"] }));
        assert_eq!(r["stats"][0], json!({ "key": "PlayerStatus.MPMax", "value": null }), "a value the save lacks");
        assert_eq!(r["stats"][1], json!({ "key": "PlayerStatus.MaxLife", "value": 12 }), "the save's value");
        assert_eq!(fr["words"]["or"], json!(["ou"]));
        assert!(r["words"]["adult_only"].as_array().unwrap().contains(&json!("hookshot")));
        assert_eq!(cliff["test"], format!("bool {chest_flag} 0"));
        let fall = &lines[index("heart.gerudo_valley.waterfall")];
        let fall_id = CATALOGUE.items[index("heart.gerudo_valley.waterfall")].placements[0];
        assert!(CATALOGUE.items[index("heart.gerudo_valley.waterfall")].test_text.ends_with(&format!("key {fall_id}")));
        assert_eq!(fall["placements"], json!([format!("{fall_id:016x}")]), "a key's placement");
        assert_eq!(cliff["placements"], json!([format!("{chest_id:016x}")]), "a chest's placement");
        let item = &CATALOGUE.items[index(CLIFF)];
        assert_eq!(cliff["effects"], json!(item.effects));
        assert!(!item.effects.is_empty());
        // (a line with needs: the catalogue's tests, as catalogue() gives them)
        let poe = "chest.hyrule_field.north_poe_chest";
        assert_eq!(lines[index(poe)]["needs_tests"], json!([[["bool IsGet.Weapon_Sword_Master 0"]]]));
        assert_eq!(r["saved_area"], Value::Null, "no caption");
        let mut caption = vec![0u8; progress::CAPTION_READ];
        caption[..4].copy_from_slice(&[4, 3, 2, 1]);
        caption[684..684 + 26].copy_from_slice(b"GerudoValley/GerudoValley_");
        s.write("saves/save/new/slot_01/caption.sav", &caption[..800]);
        assert_eq!(save_progress(s.path(), &read(1, None)).unwrap()["saved_area"], Value::Null, "a caption cut short");
        s.write("saves/save/new/slot_01/caption.sav", caption);
        assert_eq!(save_progress(s.path(), &read(1, None)).unwrap()["saved_area"], "GerudoValley");
        let ja = save_progress(s.path(), &read(1, Some("ja"))).unwrap();
        assert_eq!(ja["lines"][index(CLIFF)]["name"], cliff["name"], "a language with no texts: English");
        assert_eq!(save_progress(s.path(), &read(2, None)).unwrap_err().code, "not_found");
        assert_eq!(save_progress(s.path(), &read(100, None)).unwrap_err().code, "bad_args");
    }

    /// The placements a reference names are read from the game's map files, both layers, that actor's only; a map the
    /// game lacks gives none (its references stay unresolved). Made-up maps: no game data.
    #[test]
    fn placements_are_read_from_the_games_map_files() {
        use content::byml::{Dict, Document, Node};
        let s = Scratch::new("progress-placements");
        let actor = |gyaml: &str, id: u64| {
            let mut d = Dict::new();
            d.insert("Gyaml", Node::string(gyaml));
            d.insert("Hash", Node::UInt64(id));
            Node::Dict(d)
        };
        let map = |actors: Vec<Node>| {
            let mut root = Dict::new();
            root.insert("Actors", Node::Array(actors));
            Document { big_endian: false, version: 7, root: Some(Node::Dict(root)) }.write().unwrap()
        };
        s.write(
            "romfs/Banc/Field/Field_Child_Dynamic.bcett.byml.zs",
            map(vec![actor("Chest", 0x30), actor("Grass", 9)]),
        );
        s.write(
            "romfs/Banc/Field/Field_Child_Static.bcett.byml.zs",
            map(vec![actor("Chest", 0x10), actor("Chest", 0x20)]),
        );
        s.write("romfs/Banc/Field/Field_Adult_Dynamic.bcett.byml.zs", map(vec![actor("Chest", 0x40)]));
        let romfs = build_assets::romfs::Folder::new(&s.path().join("romfs")).unwrap();
        let (field, cave) = (("Field_Child".to_owned(), "Chest".to_owned()), ("Cave".to_owned(), "Chest".to_owned()));
        let p = read_placements(&romfs, &[field.clone(), cave.clone()]).unwrap();
        let mut ids = p[&field].clone();
        ids.sort_unstable();
        assert_eq!(ids, [0x10, 0x20, 0x30], "both layers of that map, that actor only");
        assert!(p.get(&cave).is_none_or(Vec::is_empty), "a map the game lacks");
        let text = "#chapter\t0\nchest.field.a\t0\tField\tField\tchest\titem\tbool IsTreasureBoxOpen.@Field_Child:Chest:2 0\t\t";
        let c = progress::Catalogue::read(&progress::resolve(text, &p).text).unwrap();
        assert_eq!(c.items[0].placements, [0x20], "the second by id");
        // (one layer that can't be read: the other's chest alone would be the map's first, 0x50, though the lost
        // layer's 0x40 comes before it; the map has none then, and its lines are never done)
        s.write("romfs/Banc/Field/Field_Adult_Static.bcett.byml.zs", map(vec![actor("Chest", 0x50)]));
        s.write("romfs/Banc/Field/Field_Adult_Dynamic.bcett.byml.zs", b"not a map");
        let romfs = build_assets::romfs::Folder::new(&s.path().join("romfs")).unwrap();
        let adult = ("Field_Adult".to_owned(), "Chest".to_owned());
        let p = read_placements(&romfs, &[field.clone(), adult.clone()]).unwrap();
        assert!(!p.contains_key(&adult), "a layer lost: none of the map's: {:?}", p.get(&adult));
        assert_eq!(p[&field].len(), 3, "another map, read whole, kept");
        let text = "#chapter\t0\nchest.field.b\t0\tField\tField\tchest\titem\tbool IsTreasureBoxOpen.@Field_Adult:Chest:1 0\t\t";
        let r = progress::resolve(text, &p);
        assert_eq!(r.unresolved, ["@Field_Adult:Chest:1"]);
        // (a chest the reader leaves out, its Hash 0: the next would take its rank, so that actor has none; another
        // actor of the map, read whole, is kept, as the game's catalogue keeps it)
        s.write(
            "romfs/Banc/Field/Field_Adult_Dynamic.bcett.byml.zs",
            map(vec![actor("Chest", 0), actor("Chest", 0x60), actor("Grass", 0x70)]),
        );
        let romfs = build_assets::romfs::Folder::new(&s.path().join("romfs")).unwrap();
        let grass = ("Field_Adult".to_owned(), "Grass".to_owned());
        let p = read_placements(&romfs, &[adult.clone(), grass.clone()]).unwrap();
        assert!(!p.contains_key(&adult), "a placement left out: none of that actor's: {:?}", p.get(&adult));
        assert_eq!(p[&grass], [0x70], "the map's other actor, kept");
    }

    /// A folder's flush that fails: the save's, once it is replaced, leaves the mark done and says so; a backup's, before
    /// the save is touched, fails the mark and leaves the save as it was.
    #[test]
    fn a_folder_flush_that_fails_is_said_after_the_save_is_replaced_and_fails_the_mark_before() {
        let s = Scratch::new("progress-flush");
        let file = s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let before = fs::read(&file).unwrap();
        let refuse = |name: &'static str| {
            move |dir: &Path| {
                if dir.ends_with(name) { Err(std::io::Error::other("EIO")) } else { Ok(()) }
            }
        };
        // the backups' folder: failed, nothing marked
        let e = super::mark_flushing(s.path(), &CATALOGUE, &mark(&s), &refuse("progress-backups")).unwrap_err();
        assert!(e.text.contains("EIO"), "{}", e.text);
        assert_eq!(fs::read(&file).unwrap(), before, "the save untouched");
        // the save's folder: done, said, its backup the save before
        let r = super::mark_flushing(s.path(), &CATALOGUE, &mark(&s), &refuse("slot_00")).expect("marked");
        assert!(r["unconfirmed"].as_str().is_some_and(|w| w.contains("EIO")), "{r}");
        assert_ne!(fs::read(&file).unwrap(), before, "the line marked");
        assert_eq!(fs::read(r["backup"].as_str().unwrap()).unwrap(), before, "the save before, kept");
    }

    /// A mark that made the backups' folder but could not flush its entry fails; the next one flushes it again before
    /// the save is replaced, the folder there already or not.
    #[test]
    fn a_mark_flushes_the_backups_folders_entry_again_after_one_that_failed_to() {
        let s = Scratch::new("progress-flush-again");
        let file = s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let before = fs::read(&file).unwrap();
        let saves = std::cell::Cell::new(0);
        let flush = |dir: &Path| {
            if dir.ends_with("saves") {
                saves.set(saves.get() + 1);
                if saves.get() == 1 {
                    return Err(std::io::Error::other("EIO"));
                }
            }
            Ok(())
        };
        assert!(super::mark_flushing(s.path(), &CATALOGUE, &mark(&s), &flush).is_err());
        assert_eq!(fs::read(&file).unwrap(), before, "the save untouched");
        assert!(s.path().join("saves/progress-backups").is_dir(), "the folder made, its entry not flushed");
        super::mark_flushing(s.path(), &CATALOGUE, &mark(&s), &flush).expect("marked");
        assert_eq!(saves.get(), 2, "the saves' folder flushed again before the save is replaced");
    }

    /// The save replaced, a flush of its folder that fails (EIO: a disk going away) is not a failed mark: the slot holds
    /// the marked save, and a mark retried with the read's revision would be refused as stale. It is said beside it.
    #[test]
    fn a_mark_whose_folder_is_not_flushed_is_said_done_with_its_backup() {
        let r = marked(Path::new("b/1-slot_00-progress.sav"), Err(std::io::Error::other("EIO")));
        assert_eq!(r["backup"], Path::new("b/1-slot_00-progress.sav").display().to_string());
        let why = r["unconfirmed"].as_str().expect("said");
        assert!(why.contains("the line is marked") && why.contains("read the slot again"), "{why}");
        assert!(why.contains("1-slot_00-progress.sav") && why.contains("EIO"), "{why}");
        assert!(marked(Path::new("b"), Ok(()))["unconfirmed"].is_null(), "flushed: nothing to say");
    }

    #[test]
    fn a_mark_writes_the_line_done_after_a_backup_and_never_twice() {
        let s = Scratch::new("progress-mark");
        let file = s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let before = fs::read(&file).unwrap();
        let a = mark(&s);
        let r = save_progress_mark(s.path(), &a).unwrap();
        assert_eq!(fs::read(r["backup"].as_str().unwrap()).unwrap(), before, "the save before, kept");
        let after = save_progress(s.path(), &read(0, None)).unwrap();
        assert_eq!(after["lines"][index(CLIFF)]["state"], "done");
        let none = SaveProgressMarkArgs { line: "heart.nowhere.none".to_owned(), ..mark(&s) };
        assert_eq!(save_progress_mark(s.path(), &none).unwrap_err().code, "bad_args", "no such line");
        assert_eq!(save_progress_mark(s.path(), &a).unwrap_err().code, "refused", "done already");
        let names: Vec<_> =
            fs::read_dir(s.path().join("saves/save/u/slot_00")).unwrap().flatten().map(|e| e.file_name()).collect();
        assert_eq!(names, ["progress.sav"], "no temporary file left");
    }

    /// The player read slot 0 of uid `a`; a copy or an import then made uid `b`'s slot 0 the newest. A mark of what
    /// they read must not write `b`'s adventure, nor `a`'s once it is no longer the slot's save.
    #[test]
    fn a_mark_of_a_save_no_longer_the_slots_is_refused_and_writes_nothing() {
        let s = Scratch::new("progress-stale");
        let first = s.write("saves/save/a/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let r = save_progress(s.path(), &read(0, None)).unwrap();
        let a =
            SaveProgressMarkArgs { slot: 0, line: CLIFF.to_owned(), revision: r["revision"].as_str().unwrap().into() };
        assert_eq!(a, mark(&s), "the revision the read gives");
        let second = s.write("saves/save/b/slot_00/progress.sav", progress::blank_save(&every_value(), &[7]));
        let newer = SystemTime::now() + std::time::Duration::from_secs(60);
        fs::File::options().write(true).open(&second).unwrap().set_modified(newer).unwrap();
        let (was_first, was_second) = (fs::read(&first).unwrap(), fs::read(&second).unwrap());
        let e = save_progress_mark(s.path(), &a).unwrap_err();
        assert!(e.code == "refused" && e.text.contains("changed since"), "{}", e.text);
        assert_eq!(fs::read(&first).unwrap(), was_first, "the save read, untouched");
        assert_eq!(fs::read(&second).unwrap(), was_second, "the newest, another adventure, untouched");
        assert!(!s.path().join("saves/progress-backups").exists(), "no backup made");
        // (read again: the newest is marked)
        assert!(save_progress_mark(s.path(), &mark(&s)).is_ok());
        assert_ne!(fs::read(&second).unwrap(), was_second);
        // (the same bytes made the newest under a third uid: the same save to the byte, another adventure)
        let a = mark(&s);
        let third = s.write("saves/save/c/slot_00/progress.sav", fs::read(&second).unwrap());
        let newest = SystemTime::now() + std::time::Duration::from_secs(120);
        fs::File::options().write(true).open(&third).unwrap().set_modified(newest).unwrap();
        let was_third = fs::read(&third).unwrap();
        assert!(save_progress_mark(s.path(), &a).unwrap_err().text.contains("changed since"));
        assert_eq!(fs::read(&third).unwrap(), was_third, "the copy, untouched");
    }

    /// A mark cut short (the launcher killed) leaves its temporary files: the next one removes them, as a slot's copy
    /// would carry them; anything else is left.
    #[test]
    fn a_mark_removes_what_a_mark_cut_short_left() {
        let s = Scratch::new("progress-leftovers");
        s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        s.write("saves/save/u/slot_00/progress.sav.progress-mark.123-0.tmp", b"half");
        s.write("saves/progress-backups/1-slot_00-progress.sav.progress-mark.123-1.tmp", b"half");
        s.write("saves/progress-backups/1-slot_00-2-progress.sav.progress-mark.123-2.tmp", b"half");
        save_progress_mark(s.path(), &mark(&s)).unwrap();
        assert_eq!(names(&s, "saves/save/u/slot_00"), ["progress.sav"]);
        let left = names(&s, "saves/progress-backups");
        assert!(left.len() == 1 && left[0].ends_with("-slot_00-progress.sav"), "{left:?}");
    }

    /// The files of a folder, sorted.
    fn names(s: &Scratch, rel: &str) -> Vec<String> {
        let mut n: Vec<String> =
            fs::read_dir(s.path().join(rel)).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
        n.sort();
        n
    }

    /// Files beside the save and its backups that a mark did not make, whatever they look like, are left: by a
    /// refused mark (nothing is touched before the save read is the one the player saw) and by one that writes.
    #[test]
    fn a_mark_leaves_every_file_it_did_not_make() {
        let s = Scratch::new("progress-not-ours");
        s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let slot = [
            "progress.sav.manual-copy.tmp",
            "progress.sav.123-0.tmp",
            "progress.sav.progress-mark.tmp",
            "progress.sav.progress-mark.1-x.tmp",
            "old-progress.sav.progress-mark.1-2.tmp",
        ];
        let backups =
            ["keep.tmp", "mine-progress.sav.progress-mark.1-2.tmp", "1-slot_0-progress.sav.progress-mark.1-2.tmp"];
        for n in slot {
            s.write(&format!("saves/save/u/slot_00/{n}"), b"someone's");
        }
        for n in backups {
            s.write(&format!("saves/progress-backups/{n}"), b"someone's");
        }
        let mut theirs: Vec<String> = slot.iter().map(|n| (*n).to_owned()).collect();
        theirs.push("progress.sav".to_owned());
        theirs.sort();
        // (and a mark's own leftover: a refused mark touches nothing, that one included)
        let own = s.write("saves/save/u/slot_00/progress.sav.progress-mark.1-2.tmp", b"half");
        let stale = SaveProgressMarkArgs { revision: "0".repeat(16), ..mark(&s) };
        assert!(save_progress_mark(s.path(), &stale).unwrap_err().text.contains("changed since"));
        assert!(own.exists(), "a refused mark cleans nothing");
        fs::remove_file(&own).unwrap();
        assert_eq!(names(&s, "saves/save/u/slot_00"), theirs, "a refused mark");
        assert_eq!(names(&s, "saves/progress-backups").len(), backups.len());
        save_progress_mark(s.path(), &mark(&s)).unwrap();
        assert_eq!(names(&s, "saves/save/u/slot_00"), theirs, "a mark that writes");
        let left = names(&s, "saves/progress-backups");
        assert!(backups.iter().all(|n| left.contains(&(*n).to_owned())) && left.len() == backups.len() + 1, "{left:?}");
    }

    /// A `save-work/` listed with an entry the listing could not read may hide a journal: it counts as one.
    #[test]
    fn an_entry_the_listing_cannot_read_counts_as_a_journal() {
        let name = |n: &str| Ok(std::ffi::OsString::from(n));
        assert!(!any_journal([name("a.sav"), name("b.tmp")].into_iter()));
        assert!(any_journal([name("a.sav"), name("u.journal")].into_iter()));
        assert!(any_journal([name("a.sav"), Err(std::io::Error::other("lost"))].into_iter()));
    }

    #[test]
    fn a_mark_leaves_a_file_at_the_old_fixed_temporary_name_alone() {
        let s = Scratch::new("progress-mark-temp");
        s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let planted = s.write("saves/save/u/slot_00/progress.sav.progress", b"not ours");
        let a = mark(&s);
        save_progress_mark(s.path(), &a).unwrap();
        assert_eq!(fs::read(&planted).unwrap(), b"not ours", "the temporary file is a name of its own");
    }

    #[test]
    fn backups_never_share_a_name_and_none_is_left_half_named() {
        let s = Scratch::new("progress-backups");
        let dir = s.path().join("saves/progress-backups");
        // (more than one in the same millisecond: each takes the next free name)
        let made: Vec<_> = (0u8..5).map(|n| new_backup(&dir, 3, &[n; 4], &dir_synced).unwrap()).collect();
        for (n, p) in made.iter().enumerate() {
            assert_eq!(fs::read(p).unwrap(), [n as u8; 4], "{}", p.display());
        }
        let names: Vec<_> =
            fs::read_dir(&dir).unwrap().flatten().map(|e| e.file_name().into_string().unwrap()).collect();
        assert_eq!(names.len(), 5);
        assert!(names.iter().all(|n| n.ends_with("-progress.sav")), "only whole copies under their names: {names:?}");
    }

    #[test]
    fn a_save_that_is_too_large_or_not_a_file_is_not_read() {
        let s = Scratch::new("progress-bounded");
        let file = s.write("saves/save/u/slot_00/progress.sav", vec![0u8; SAVE_MAX as usize + 1]);
        let a = SaveProgressMarkArgs { slot: 0, line: CLIFF.to_owned(), revision: String::new() };
        for e in [save_progress(s.path(), &read(0, None)).unwrap_err(), save_progress_mark(s.path(), &a).unwrap_err()] {
            assert!(e.text.contains("is larger than"), "{}", e.text);
        }
        assert_eq!(read_save(&file).unwrap_err().code, "failed");
        fs::write(&file, vec![0u8; SAVE_MAX as usize]).unwrap();
        assert_eq!(read_save(&file).unwrap().len() as u64, SAVE_MAX, "the limit itself is let through");
        let dir = s.path().join("saves/save/u/slot_01/progress.sav");
        fs::create_dir_all(&dir).unwrap();
        let e = save_progress(s.path(), &read(1, None)).unwrap_err();
        assert!(e.text.contains("not a regular file"), "{}", e.text);
    }

    #[test]
    fn a_read_follows_the_running_game_and_is_refused_while_a_journal_waits() {
        let s = Scratch::new("progress-read-refused");
        s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let mut caption = vec![0u8; progress::CAPTION_READ];
        caption[..4].copy_from_slice(&[4, 3, 2, 1]);
        caption[684..684 + 26].copy_from_slice(b"GerudoValley/GerudoValley_");
        s.write("saves/save/u/slot_00/caption.sav", caption);
        assert_eq!(save_progress(s.path(), &read(0, None)).unwrap()["saved_area"], "GerudoValley");
        // (the game's run holds the lock all along: its save is read, without the caption, maybe another save's)
        let playing = build_base::lock::SaveLock::take(s.path()).unwrap().expect("the lock");
        let r = save_progress(s.path(), &read(0, None)).expect("read while the game plays");
        assert_eq!(r["saved_area"], Value::Null, "no caption without the lock");
        s.write("saves/save-work/u.journal", b"pending");
        assert_eq!(save_progress(s.path(), &read(0, None)).unwrap_err().code, "failed", "the game writes the save");
        // (a slot's first save, still in its journal: no file in the slot yet, and the journal said, not not_found)
        assert_eq!(save_progress(s.path(), &read(1, None)).unwrap_err().code, "failed", "a first save written");
        fs::remove_file(s.path().join("saves/save-work/u.journal")).unwrap();
        // (a journal that appears while the save is read: what was read may be half the game's write)
        let journal = s.path().join("saves/save-work/u.journal");
        let writing = |f: &Path| {
            fs::write(&journal, b"pending").unwrap();
            read_save(f)
        };
        let e = progress_reading(s.path(), &CATALOGUE, &read(0, None), &writing).unwrap_err();
        assert_eq!(e.code, "failed", "a journal after the read");
        drop(playing);
        assert_eq!(save_progress(s.path(), &read(0, None)).unwrap_err().code, "refused", "a journal waits");
        fs::remove_file(s.path().join("saves/save-work/u.journal")).unwrap();
        assert!(save_progress(s.path(), &read(0, None)).is_ok(), "nothing in the way, it is read");
    }

    #[test]
    fn a_mark_is_refused_while_the_game_has_a_save_journal_to_replay() {
        let s = Scratch::new("progress-journal");
        let file = s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        s.write("saves/save-work/u.journal", b"pending");
        let before = fs::read(&file).unwrap();
        let a = mark(&s);
        assert_eq!(save_progress_mark(s.path(), &a).unwrap_err().code, "refused");
        assert_eq!(fs::read(&file).unwrap(), before, "the save untouched");
    }

    #[test]
    fn a_mark_is_refused_while_the_save_journal_cannot_be_read() {
        let s = Scratch::new("progress-journal-unread");
        let file = s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        // (a file where the folder should be: read_dir fails, and what it holds is not known)
        s.write("saves/save-work", b"not a folder");
        let before = fs::read(&file).unwrap();
        let a = mark(&s);
        assert_eq!(save_progress_mark(s.path(), &a).unwrap_err().code, "refused");
        assert_eq!(fs::read(&file).unwrap(), before, "the save untouched");
    }

    #[test]
    fn a_mark_is_refused_while_the_profiles_saves_are_held() {
        let s = Scratch::new("progress-playing");
        let file = s.write("saves/save/u/slot_00/progress.sav", progress::blank_save(&every_value(), &[]));
        let before = fs::read(&file).unwrap();
        // (the game's run holds it from the builder's play, and the launcher's import, copy or mark holds it too)
        let playing = build_base::lock::SaveLock::take(s.path()).unwrap().expect("the lock");
        let a = mark(&s);
        let e = save_progress_mark(s.path(), &a).unwrap_err();
        assert_eq!(e.code, "refused");
        assert_eq!(fs::read(&file).unwrap(), before, "the save untouched");
        drop(playing);
        assert!(save_progress_mark(s.path(), &a).is_ok(), "the game closed, it is written");
    }
}
