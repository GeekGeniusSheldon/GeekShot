//! What a start of the game opens on (`storage.saves.start`): the newest save, and the launcher's save slot.
//!
//! **The newest save.** The remake has one save the player chooses (its `slot_NN` folders are the game's own autosave
//! slots); the title screen's file list opens on the most recent `progress.sav`, which is looked up here (the Skip
//! title screen mod presses on to it, and leaves a first launch on the title screen, where a new game can start).
//! It moved here from the native mod.
//!
//! **The launcher's save slot.** `HOS_START_SLOT=<n>` starts this run on the save in `slot_<nn>` instead of the newest.
//!
//! **The save slots mod's folders.** The game's own six slots a quest are `slot_00` to `slot_05`; the save slots mod
//! (`game/mods/save-slots`) numbers 50 a quest, the two quests taking turns past the game's six. [`file_slot`] and
//! [`quest_slot`] are that numbering and its inverse, shared with the mod and the title skip ([`crate::title_skip`]),
//! so a folder is turned back into its quest and slot.
//!
//! The launcher's save picker sets it for one run; unset, the skip is as before (the newest save, while the row is on).
//! An explicit slot is followed only while the Skip title row is on (with it off the title shows), and never changes the row. A slot that has no save
//! (no `progress.sav`, or an empty one), or a value that is no slot, leaves the title screen's file list for the
//! player, with a log line: the skip never starts a new game, nor loads another slot, on a choice it cannot follow.
//!
//! The skip picks the slot as the file list's card does (`crate::title_skip`), so no cursor is moved.

use std::path::{Path, PathBuf};
use std::time::UNIX_EPOCH;

use crate::bindings::{SaveStart, SaveStartKind};

/// The newest save found: its file and its time.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NewestSave {
    /// The `progress.sav` found.
    pub path: PathBuf,
    /// Its modification time, seconds since the epoch.
    pub mtime: u64,
}

/// A file's modification time in seconds since the epoch, 0 when there is none.
fn file_time(path: &Path) -> u64 {
    std::fs::metadata(path)
        .and_then(|m| m.modified())
        .ok()
        .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
        .map_or(0, |d| d.as_secs())
}

/// A folder's subfolders' names, a link to a folder too, as the C's search followed it (`None` when it cannot be
/// read).
fn folders(dir: &Path) -> Option<Vec<String>> {
    let rd = std::fs::read_dir(dir).ok()?;
    Some(
        rd.filter_map(Result::ok)
            .filter(|e| e.path().is_dir())
            .filter_map(|e| e.file_name().into_string().ok())
            .collect(),
    )
}

/// Whether a folder's name is one of the game's slots (`slot_*`; any case on Windows, as its file search matches).
fn is_slot(name: &str) -> bool {
    let head = name.get(..5);
    if cfg!(windows) { head.is_some_and(|h| h.eq_ignore_ascii_case("slot_")) } else { head == Some("slot_") }
}

/// The newest `progress.sav` in one profile's slots: the game writes a new save to a slot of its own choosing, so the
/// file's time is the save's.
fn profile_save(profile: &Path) -> Option<NewestSave> {
    let mut best: Option<NewestSave> = None;
    for slot in folders(profile)?.into_iter().filter(|s| is_slot(s)) {
        let path = profile.join(&slot).join("progress.sav");
        let mtime = file_time(&path);
        if mtime > best.as_ref().map_or(0, |b| b.mtime) {
            best = Some(NewestSave { path, mtime });
        }
    }
    best
}

/// The newest `progress.sav` under `saves/save/<profile>/slot_*` (`hos_game_newest_save`; `saves` the saves' folder:
/// the profile's `saves/`, `LONGSHOT_PROFILE`, else the user folder): `None` when there is none. Profiles whose name starts with a dot are not
/// looked in.
#[must_use]
pub fn newest_save(saves_dir: &Path) -> Option<NewestSave> {
    if saves_dir.as_os_str().is_empty() {
        return None;
    }
    let saves = saves_dir.join("save");
    let mut best: Option<NewestSave> = None;
    for profile in folders(&saves)?.into_iter().filter(|p| !p.starts_with('.')) {
        if let Some(found) = profile_save(&saves.join(profile))
            && found.mtime > best.as_ref().map_or(0, |b| b.mtime)
        {
            best = Some(found);
        }
    }
    best
}

/// [`newest_save`] in the run's saves folder (the profile's `saves/`, else the user folder).
#[must_use]
pub fn newest_save_here() -> Option<NewestSave> {
    // (the saves' folder: a launcher profile's saves/, else the user folder)
    newest_save(&host_sys::paths::dir(host_sys::paths::Dir::Saves)?)
}

/// The most saves a quest has (the Save slots mod's).
pub const QUEST_SLOTS: u32 = 50;

/// The Normal Quest's slot whose saves are in `slot_<folder>`, as the game numbers them: the folder's number below 6;
/// past the game's own twelve folders the Save slots mod's even ones, in turn (`slot_12` is slot 6, `slot_24` slot 12).
/// `None` for a Master Quest folder.
#[must_use]
pub fn normal_slot(folder: u32) -> Option<u32> {
    match folder {
        0..=5 => Some(folder),
        12..=SLOT_MAX if folder.is_multiple_of(2) => Some(6 + (folder - 12) / 2),
        _ => None,
    }
}

/// The account whose saves the game plays: the same in every build (`user_uid` in `host/nn_applet.c`).
pub const ACCOUNT: &str = "5a3c9e1f0b7d24680000000000000001";

/// The Normal Quest's slots that hold a save in `saves` (the saves' folder, as [`newest_save`] takes it), each with the
/// time of its `progress.sav`, by slot number: the game's account's alone.
#[must_use]
pub fn slots(saves: &Path) -> Vec<(u32, u64)> {
    let user = saves.join("save").join(ACCOUNT);
    let mut found = std::collections::BTreeMap::new();
    for name in folders(&user).unwrap_or_default() {
        let Some(slot) = slot_number(&name).and_then(normal_slot) else { continue };
        let folder = user.join(&name);
        if saved(&folder) {
            found.insert(slot, file_time(&folder.join("progress.sav")));
        }
    }
    found.into_iter().collect()
}

/// The switch the launcher sets.
pub const SWITCH: &str = "HOS_START_SLOT";
/// The highest slot number (`slot_00` to `slot_99`).
pub const SLOT_MAX: u32 = 99;

/// The game's own slots a quest: `slot_00` to `slot_05`, Master Quest's the same six again as `slot_06` to
/// `slot_11`.
pub const GAME_SLOTS: u32 = 6;
/// The slots a quest has with the save slots mod (`game/mods/save-slots`): 50, the two quests taking turns past the
/// game's six, so the folders run `slot_00` to `slot_99`.
pub const SLOTS_PER_QUEST: u32 = QUEST_SLOTS;

/// The folder the save slots mod gives a quest's slot (`logical`, 0 up): the game's own below [`GAME_SLOTS`], else the
/// two quests taking turns (normal `12, 14, ... 98`, Master Quest `13, 15, ... 99`). The mod numbers the folders with
/// it ([`crate::save_start`] is where `game/mods/save-slots/src/files.rs` gets it): [`quest_slot`] turns one back.
#[must_use]
pub fn file_slot(master_quest: bool, logical: u32) -> u32 {
    if logical < GAME_SLOTS {
        logical + if master_quest { GAME_SLOTS } else { 0 }
    } else {
        2 * GAME_SLOTS + 2 * (logical - GAME_SLOTS) + u32::from(master_quest)
    }
}

/// The quest and slot a folder is, as the save slots mod numbers them: `(master_quest, logical)`, or `None` when the
/// folder is no slot. The 100 slots are [`file_slot`]'s own; `slot_06` to `slot_11` are the game's Master Quest, and
/// past them the normal quest takes the even folders and Master Quest the odd.
#[must_use]
pub fn quest_slot(folder: u32) -> Option<(bool, u32)> {
    if folder < GAME_SLOTS {
        Some((false, folder))
    } else if folder < 2 * GAME_SLOTS {
        Some((true, folder - GAME_SLOTS))
    } else if folder <= SLOT_MAX {
        let past = folder - 2 * GAME_SLOTS;
        let logical = GAME_SLOTS + past / 2;
        (logical < SLOTS_PER_QUEST).then_some((past % 2 == 1, logical))
    } else {
        None
    }
}

/// What a run starts on.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub enum Start {
    /// No slot asked for: the newest save, while the Skip title row is on (as before).
    #[default]
    Newest,
    /// The slot asked for has a save.
    Slot {
        /// The slot's number.
        slot: u32,
    },
    /// A choice the skip cannot follow: the title screen's file list is left for the player.
    List {
        /// The switch's text, as set.
        asked: String,
        /// Why, for the log.
        why: String,
    },
}

impl Start {
    /// Whether the run's start was chosen by the switch (the launcher's), whatever the row says.
    #[must_use]
    pub fn explicit(&self) -> bool {
        !matches!(self, Start::Newest)
    }
}

/// The switch's value as a slot number: `Ok(None)` unset or empty, `Err` for anything but a whole number from 0 to
/// [`SLOT_MAX`].
pub fn parse(value: Option<&str>) -> Result<Option<u32>, String> {
    let Some(v) = value.map(str::trim).filter(|v| !v.is_empty()) else { return Ok(None) };
    match v.parse::<u32>() {
        Ok(n) if n <= SLOT_MAX && v.bytes().all(|b| b.is_ascii_digit()) => Ok(Some(n)),
        _ => Err(format!("{v:?} is no slot (0 to {SLOT_MAX})")),
    }
}

/// A slot folder's number: `slot_NN` (any case on Windows, as its file search matches).
pub fn slot_number(name: &str) -> Option<u32> {
    let head = name.get(..5)?;
    let ok = if cfg!(windows) { head.eq_ignore_ascii_case("slot_") } else { head == "slot_" };
    let digits = &name[5..];
    (ok && digits.len() == 2 && digits.bytes().all(|b| b.is_ascii_digit())).then(|| digits.parse().ok()).flatten()
}

/// Whether a slot folder holds a save: a `progress.sav` that is not empty.
fn saved(slot: &Path) -> bool {
    std::fs::metadata(slot.join("progress.sav")).is_ok_and(|m| m.is_file() && m.len() > 0)
}

/// The run's start: the switch's `value` against the newest save found (`.../save/<profile>/slot_NN/progress.sav`,
/// the one the file list opens on). The chosen slot is looked for in that save's profile.
#[must_use]
pub fn resolve(value: Option<&str>, newest: Option<&Path>) -> Start {
    let slot = match parse(value) {
        Ok(None) => return Start::Newest,
        Ok(Some(n)) => n,
        Err(why) => return Start::List { asked: value.unwrap_or_default().trim().to_owned(), why },
    };
    let asked = slot.to_string();
    let list = |why: String| Start::List { asked: asked.clone(), why };
    let Some(profile) = newest.and_then(Path::parent).and_then(Path::parent) else {
        return list("there is no saved game".into());
    };
    if !saved(&profile.join(format!("slot_{slot:02}"))) {
        return list(format!("slot_{slot:02} has no save"));
    }
    Start::Slot { slot }
}

/// The start as `storage.saves.start` gives it: [`resolve`] of the run's switch against [`newest_save_here`].
#[must_use]
pub fn start_here() -> SaveStart {
    let newest = newest_save_here();
    let start = resolve(host_sys::paths::switch(SWITCH).as_deref(), newest.as_ref().map(|s| s.path.as_path()));
    to_record(newest.map(|s| s.path.display().to_string()), start)
}

/// The record of a start.
#[must_use]
pub fn to_record(newest: Option<String>, start: Start) -> SaveStart {
    match start {
        Start::Newest => SaveStart { newest, kind: SaveStartKind::Newest, slot: None, asked: None, why: None },
        Start::Slot { slot } => SaveStart {
            newest,
            kind: SaveStartKind::Slot,
            slot: Some(i64::from(slot)),
            asked: Some(slot.to_string()),
            why: None,
        },
        Start::List { asked, why } => {
            SaveStart { newest, kind: SaveStartKind::List, slot: None, asked: Some(asked), why: Some(why) }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_account_is_the_one_the_host_gives_the_game() {
        let host = include_str!("../../../../host/nn_applet.c");
        let words = format!("user_uid[2] = {{0x{}ULL, 0x{}ULL}}", &ACCOUNT[16..], &ACCOUNT[..16]);
        assert!(host.contains(&words), "host/nn_applet.c's user_uid is not {ACCOUNT}: {words}");
    }

    #[test]
    fn the_slots_listed_are_the_games_accounts_saves_that_are_not_empty() {
        let root = std::env::temp_dir().join(format!("longshot-slots-{}", std::process::id()));
        let put = |user: &str, slot: &str, bytes: &[u8]| {
            let dir = root.join("save").join(user).join(slot);
            std::fs::create_dir_all(&dir).unwrap();
            std::fs::write(dir.join("progress.sav"), bytes).unwrap();
        };
        put(ACCOUNT, "slot_01", b"save");
        put(ACCOUNT, "slot_12", b"save");
        put(ACCOUNT, "slot_02", b"");
        put(ACCOUNT, "slot_+3", b"save");
        put("another", "slot_04", b"save");
        let found: Vec<u32> = slots(&root).into_iter().map(|(s, _)| s).collect();
        let _ = std::fs::remove_dir_all(&root);
        assert_eq!(found, [1, 6]);
    }

    #[test]
    fn a_folder_is_the_normal_quests_slot_as_the_game_numbers_it() {
        assert_eq!([0, 5, 12, 14, 24, 58, 98].map(normal_slot), [0, 5, 6, 7, 12, 29, 49].map(Some));
        // (Master Quest's folders, and one past the last)
        assert_eq!([6, 11, 13, 99, 100].map(normal_slot), [None; 5]);
    }
    use host_sys::fake;

    fn profile(name: &str, slots: &[(&str, usize)]) -> PathBuf {
        let d = std::env::temp_dir().join(format!("skip-title-slot-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        let p = d.join("save").join("0123");
        for (slot, size) in slots {
            std::fs::create_dir_all(p.join(slot)).unwrap();
            std::fs::write(p.join(slot).join("progress.sav"), vec![1u8; *size]).unwrap();
        }
        p
    }

    /// The save slots mod's numbering: the game's own six, then the two quests taking turns to `slot_99`, and back
    /// from a folder to the quest and slot it is.
    #[test]
    fn a_slot_s_folder_is_its_quest_and_record_and_back() {
        for i in 0..GAME_SLOTS {
            assert_eq!(file_slot(false, i), i);
            assert_eq!(file_slot(true, i), GAME_SLOTS + i);
        }
        assert_eq!((file_slot(false, 6), file_slot(true, 6)), (12, 13));
        assert_eq!((file_slot(false, 7), file_slot(true, 7)), (14, 15));
        assert_eq!((file_slot(false, 49), file_slot(true, 49)), (98, 99));
        let mut seen = std::collections::BTreeSet::new();
        for mq in [false, true] {
            for i in 0..SLOTS_PER_QUEST {
                let f = file_slot(mq, i);
                assert_eq!(quest_slot(f), Some((mq, i)), "slot_{f:02}");
                assert!(seen.insert(f), "each folder once");
            }
        }
        assert_eq!(seen.len(), 100);
        assert_eq!(seen.last(), Some(&(2 * GAME_SLOTS + 2 * (SLOTS_PER_QUEST - GAME_SLOTS) - 1)));
        assert_eq!(quest_slot(2 * GAME_SLOTS), Some((false, GAME_SLOTS)), "the first normal slot past the game's");
        assert_eq!(quest_slot(2 * GAME_SLOTS + 1), Some((true, GAME_SLOTS)), "Master Quest's beside it");
        assert_eq!(quest_slot(SLOT_MAX + 1), None, "past slot_99");
    }

    #[test]
    fn unset_is_the_newest_as_before() {
        assert_eq!(resolve(None, None), Start::Newest);
        assert_eq!(resolve(Some("  "), None), Start::Newest);
        assert!(!Start::Newest.explicit());
    }

    #[test]
    fn a_saved_slot_of_the_newest_saves_profile_is_followed() {
        let p = profile("slots", &[("slot_00", 8), ("slot_02", 8), ("slot_05", 8), ("slot_07", 0)]);
        let newest = p.join("slot_05").join("progress.sav");
        assert_eq!(resolve(Some("2"), Some(&newest)), Start::Slot { slot: 2 });
        assert_eq!(resolve(Some("05"), Some(&newest)), Start::Slot { slot: 5 });
        assert!(resolve(Some("0"), Some(&newest)).explicit());
        let _ = std::fs::remove_dir_all(p.parent().unwrap().parent().unwrap());
    }

    #[test]
    fn a_record_says_each_start() {
        let r = to_record(None, Start::Slot { slot: 5 });
        assert_eq!((r.kind, r.slot, r.asked.as_deref()), (SaveStartKind::Slot, Some(5), Some("5")));
        let r = to_record(Some("s".into()), Start::List { asked: "x".into(), why: "no".into() });
        assert_eq!((r.kind, r.why.as_deref(), r.newest.as_deref()), (SaveStartKind::List, Some("no"), Some("s")));
        assert_eq!(to_record(None, Start::Newest).kind, SaveStartKind::Newest);
    }

    #[test]
    fn a_missing_or_empty_slot_or_no_slot_leaves_the_list() {
        let p = profile("missing", &[("slot_00", 8), ("slot_07", 0)]);
        let newest = p.join("slot_00").join("progress.sav");
        let list = |v: &str| matches!(resolve(Some(v), Some(&newest)), Start::List { .. });
        assert!(list("3"), "a slot that is not there");
        assert!(list("7"), "an empty save");
        assert!(list("100") && list("-1") && list("x") && list("1.5"), "no slot");
        match resolve(Some("3"), Some(&newest)) {
            Start::List { asked, why } => assert_eq!((asked.as_str(), why.as_str()), ("3", "slot_03 has no save")),
            other => panic!("{other:?}"),
        }
        assert!(matches!(resolve(Some("0"), None), Start::List { .. }), "no saved game at all: never a new game");
        let _ = std::fs::remove_dir_all(p.parent().unwrap().parent().unwrap());
    }

    #[test]
    fn the_newest_save_of_every_profile() {
        let root = std::env::temp_dir().join(format!("longshot-skip-title-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        assert_eq!(newest_save(&root), None, "no save folder");
        let slot = root.join("save").join("0001").join("slot_00");
        std::fs::create_dir_all(&slot).expect("a slot");
        std::fs::create_dir_all(root.join("save").join(".hidden").join("slot_00")).expect("a hidden profile");
        assert_eq!(newest_save(&root), None, "no progress.sav yet");
        std::fs::write(slot.join("progress.sav"), b"x").expect("a save");
        let found = newest_save(&root).expect("the save");
        assert_eq!(found.path, slot.join("progress.sav"));
        assert!(found.mtime > 0);
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn the_newest_save_is_the_save_folders_not_the_user_folders() {
        // (LONGSHOT_PROFILE: a launcher profile's saves, the host's hos_saves_root; the user folder's own saves are another
        // profile's and never looked at)
        let root = std::env::temp_dir().join(format!("longshot-skip-title-saves-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let (user, profile) = (root.join("user"), root.join("profiles").join("two"));
        for (base, text) in [(&user, b"user's".as_slice()), (&profile, b"profile's".as_slice())] {
            let slot = base.join("save").join("0001").join("slot_00");
            std::fs::create_dir_all(&slot).expect("a slot");
            std::fs::write(slot.join("progress.sav"), text).expect("a save");
        }
        fake::reset();
        fake::set_dir(host_sys::paths::Dir::User, &user);
        assert_eq!(
            newest_save_here().map(|s| s.path),
            Some(user.join("save/0001/slot_00/progress.sav")),
            "unset: the user folder's"
        );
        fake::set_dir(host_sys::paths::Dir::Saves, &profile);
        assert_eq!(
            newest_save_here().map(|s| s.path),
            Some(profile.join("save/0001/slot_00/progress.sav")),
            "a profile: its saves alone"
        );
        let _ = std::fs::remove_dir_all(&root);
    }
}
