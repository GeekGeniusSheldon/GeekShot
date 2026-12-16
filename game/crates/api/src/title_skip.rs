//! The title skip (`storage.saves.titleSkip`): a run that starts in a save, with no title screen, file list or check
//! and no presses. Ported from #2464 (the Skip title row's direct load) and #1577 (`HOS_BOOT_SAVE`), as one mechanism
//! for players and tests.
//!
//! 1. **The save** ([`arm`], at `game_init`, before the game reads its title: a system mod's `system.titleSkip`
//!    toggle on; the launcher's slot alone arms nothing): the launcher's slot (`HOS_START_SLOT`, a test's too), else the
//!    newest save the file list can load: a slot folder with its `progress.sav` and `caption.sav`, the newest by
//!    `progress.sav`'s time. A slot is a `slot_00` to `slot_05` folder, and while the save slots mod loads this run,
//!    any of the 100 folders it numbers (`slot_00` to `slot_99`, each turned back into its quest and record with
//!    [`save_start::quest_slot`]); with the mod off, `slot_06` and up are refused as before. (A slot with no
//!    `caption.sav` has no record on the list.) The graph's change is for good, so the choice is made from the files
//!    before it ([`shown`]): with the mod's folders, all [`SHOWN`] Normal records are candidates (#3509); with no slot asked, the newest of those. A slot asked for
//!    keeps its contract, that save or none: one the list cannot show is `refused`, never swapped for another save.
//!    None: `refused`, and nothing changes: the title as before.
//! 2. Explicit slots keep the interactive title graph. At its button wait, [`answer_explicit`] selects the
//!    requested card before directing Continue to load. An unavailable card leaves the title interactive.
//! 3. Automatic starts use [`served`] to skip the title. [`step`] selects the newest usable card once the list
//!    is ready, with a 10-second settle deadline and a 90-second overall deadline. Once this graph is served,
//!    a failed automatic pick can leave the game to load its previous selection.
//!
//! On a game build other than the one the pick's addresses are of ([`game_core::title::this_build`]): `refused`.
//!
//! The title's graph started unchanged while a skip waited (it was read before the mod asked): `refused`, the title
//! shows.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, PoisonError};
use std::time::{Duration, Instant};

use crate::bindings::{TitleSkip, TitleSkipState};
use crate::save_start;

/// The title's graph, as [`content::layers::key`] spells a path.
pub const GRAPH: &str = "sequence/normaltitle.module.ainb";
/// The slots the save list's six records hold, without the save slots mod.
pub const SLOTS: u32 = save_start::GAME_SLOTS;
/// The save slots system mod (`game/mods/save-slots`): this run's slots are its 100 folders.
pub const SLOTS_MOD: &str = "system/save-slots";
/// How long the pick may wait, from the changed graph's serving, for the title to start and its list's records to load.
pub const GIVE_UP: Duration = Duration::from_secs(90);
/// How long a save list that is there but still reading its records may take, from the pick's first sight of it, before
/// the skip gives up: a list that never finishes reading would otherwise hold the changed graph for [`GIVE_UP`].
pub const SETTLE: Duration = Duration::from_secs(10);
/// Normal Quest candidates on disk. The live list can still lack a usable
/// caption if the allocation reserve stopped recovery. Master Quest uses a separate list.
pub const SHOWN: u32 = save_start::SLOTS_PER_QUEST;

#[derive(Debug, Default)]
struct Skip {
    state: Option<TitleSkipState>,
    slot: Option<u32>,
    /// The candidate's quest, even with the original six records per quest.
    quest: Option<bool>,
    /// The save's record in that quest's list.
    record: Option<u32>,
    /// How many records the list holds: the mod's 50 a quest, else the game's 6.
    records: u32,
    /// The automatic start (no slot asked): its pick may fall back to the list's newest usable save.
    fallback: bool,
    save: Option<PathBuf>,
    why: Option<String>,
    /// The changed graph, once written.
    file: Option<PathBuf>,
    /// When the changed graph was first served.
    since: Option<Instant>,
    /// When the pick first found the list there but still reading its records ([`SETTLE`] gives up).
    unready: Option<Instant>,
}

static SKIP: Mutex<Skip> = Mutex::new(Skip {
    state: None,
    slot: None,
    quest: None,
    record: None,
    records: 0,
    fallback: false,
    save: None,
    why: None,
    file: None,
    since: None,
    unready: None,
});
/// A skip is waiting or changed: what [`served`] and [`step`] cost one load for otherwise.
static LIVE: AtomicBool = AtomicBool::new(false);

fn lock() -> std::sync::MutexGuard<'static, Skip> {
    SKIP.lock().unwrap_or_else(PoisonError::into_inner)
}

impl Skip {
    fn record(&self) -> TitleSkip {
        TitleSkip {
            state: self.state.unwrap_or(TitleSkipState::None),
            slot: self.slot.map(i64::from),
            save: self.save.as_ref().map(|p| p.display().to_string()),
            why: self.why.clone(),
        }
    }

    fn end(&mut self, state: TitleSkipState, why: impl Into<String>) {
        let why = why.into();
        host_sys::log::info(&format!(
            "skip title: {why}: {}",
            match state {
                TitleSkipState::Failed => "the game loads the save its list last held",
                _ => "the title screen stays",
            }
        ));
        self.state = Some(state);
        self.why = Some(why);
        LIVE.store(false, Ordering::Release);
    }
}

/// The record a slot folder holds, when it holds a `progress.sav` that is not empty and a `caption.sav`: its quest's
/// record in the save slots mod's numbering ([`save_start::quest_slot`]), or `None` when the folder is no slot. The
/// game's own `slot_00` to `slot_05` are records 0 to 5.
#[must_use]
pub fn loadable(slot: &Path) -> Option<u32> {
    let n = save_start::slot_number(slot.file_name()?.to_str()?)?;
    let (_, record) = save_start::quest_slot(n)?;
    let file = |name| std::fs::metadata(slot.join(name)).is_ok_and(|m| m.is_file() && m.len() > 0);
    (file("progress.sav") && file("caption.sav")).then_some(record)
}

/// Whether the save slots mod makes the folders past the game's six this run, as the loader's scan chose at the start:
/// it sizes its caption manager before any mod starts, so its slots, or the game's own, are a run's for good.
fn slots_loaded() -> bool {
    crate::system::loads_at_start(SLOTS_MOD)
}

/// The save to start in: `asked` (a slot in the mounted account), else the newest loadable one under `saves`.
/// `Err` says why there is none.
pub fn choose(saves: &Path, asked: Option<u32>) -> Result<(u32, PathBuf), String> {
    choose_in(saves, asked, slots_loaded())
}

/// Whether the title's list can show the save of `record` in its quest (`master_quest`), the run's slots the save
/// slots mod's (`slots`) or the game's own: the game's six all, the mod's the normal quest's [`SHOWN`].
#[must_use]
pub fn shown(master_quest: bool, record: u32, slots: bool) -> bool {
    if slots { !master_quest && record < SHOWN } else { record < SLOTS }
}

/// [`choose`] over the run's slots: with save slots' `slots` on, the 100 folders it numbers; off, the game's own six.
///
/// The title's graph is changed for good once served, so the choice is made here, before it, from the files: a skip
/// whose pick could find no save on the title's list would end with the title gone (BeanBot L1). With no slot asked,
/// the newest save the list can show ([`shown`]). A slot asked for that the list cannot show (Master Quest's) is
/// refused, the title left as it is, as main left it: a slot asked for is that save or none, never another one in its
/// place (BeanBot L2 on #3635).
fn choose_in(saves: &Path, asked: Option<u32>, slots: bool) -> Result<(u32, PathBuf), String> {
    let profile = saves.join("save").join(save_start::ACCOUNT);
    let dirs: Vec<PathBuf> = std::fs::read_dir(profile)
        .map_err(|_| "the save folder cannot be read")?
        .filter_map(Result::ok)
        .map(|e| e.path())
        .collect();
    let time = |p: &Path| std::fs::metadata(p.join("progress.sav")).and_then(|m| m.modified()).ok();
    let folder = |p: &Path| p.file_name().and_then(|n| n.to_str()).and_then(save_start::slot_number);
    let found: Vec<(u32, &PathBuf, bool)> = dirs
        .iter()
        .filter_map(|p| {
            let n = folder(p)?;
            if !slots && n >= save_start::GAME_SLOTS {
                return None;
            }
            loadable(p)?;
            let (master_quest, record) = save_start::quest_slot(n)?;
            Some((n, p, shown(master_quest, record, slots)))
        })
        .collect();
    let newest_shown = found.iter().filter(|f| f.2).max_by_key(|(_, p, _)| time(p));
    let range = if slots { "slot_00 to slot_99" } else { "slot_00 to slot_05" };
    let Some(a) = asked else {
        return match newest_shown {
            Some((n, p, _)) => Ok((*n, p.join("progress.sav"))),
            None if found.is_empty() => {
                Err(format!("no save the file list can load ({range}, with progress.sav and caption.sav)"))
            }
            None => Err(format!(
                "no save the title's list can show ({range}: the normal quest's slots): the title \
                 stays, as before the changed graph"
            )),
        };
    };
    match found.iter().find(|(n, _, _)| *n == a) {
        None => Err(format!("slot_{a:02} has no save the file list can load (progress.sav and caption.sav, {range})")),
        Some((n, p, true)) => Ok((*n, p.join("progress.sav"))),
        Some(_) => Err(format!(
            "slot_{a:02} is a record the title's list cannot show (Master Quest's), and a slot asked for is never \
             swapped for another save: the title stays, as before the changed graph"
        )),
    }
}

/// Arms this run's skip at the start (`game_init`, and the fake game's mod start) when `on` (a system mod's
/// `system.titleSkip` toggle). The launcher's slot (`HOS_START_SLOT`) only says which save the skip starts in: the
/// launcher keeps the save a player last picked in the profile for every run, so a slot alone, with the toggle off,
/// leaves the title screen as it was before the Mod API.
pub fn arm(on: bool) {
    if on {
        skip();
    }
}

/// Asks for this run's skip: the launcher's slot, else the newest. One a run: a later call gives the first one's
/// state.
pub fn skip() -> TitleSkip {
    let asked = save_start::parse(host_sys::paths::switch(save_start::SWITCH).as_deref());
    let saves = host_sys::paths::dir(host_sys::paths::Dir::Saves).unwrap_or_default();
    skip_in(&saves, asked, slots_loaded())
}

/// [`skip`] over the run's saves: `asked` the switch's slot or why it is no slot, `slots` whether the save slots mod's
/// 100 folders are this run's (the loader's scan's answer, which a test cannot set: it is one for the process).
fn skip_in(saves: &Path, asked: Result<Option<u32>, String>, slots: bool) -> TitleSkip {
    let mut s = lock();
    if s.state.is_some() {
        return s.record();
    }
    if !game_core::title::this_build() {
        s.end(TitleSkipState::Refused, "this is not the game build the save list's addresses are of");
        return s.record();
    }
    let asked = match asked {
        Ok(n) => n,
        Err(why) => {
            s.end(TitleSkipState::Refused, format!("{}: {why}", save_start::SWITCH));
            return s.record();
        }
    };
    match choose_in(saves, asked, slots) {
        Ok((n, save)) => {
            let Some((master_quest, record)) = save_start::quest_slot(n) else {
                s.slot = Some(n);
                s.end(TitleSkipState::Refused, format!("slot_{n:02} is no slot the save list holds"));
                return s.record();
            };
            host_sys::log::info(&format!(
                "skip title: starting in slot_{n:02} ({}), past the title screen",
                save.display()
            ));
            s.state = Some(TitleSkipState::Waiting);
            s.slot = Some(n);
            // The same logical index in Master Quest names a different save even without Save slots.
            s.quest = Some(master_quest);
            s.record = Some(record);
            s.records = if slots { save_start::SLOTS_PER_QUEST } else { SLOTS };
            s.fallback = asked.is_none();
            s.save = Some(save);
            LIVE.store(true, Ordering::Release);
        }
        Err(why) => {
            s.slot = asked;
            s.end(TitleSkipState::Refused, why);
        }
    }
    s.record()
}

/// This run's skip (`storage.saves.titleSkip`).
#[must_use]
pub fn state() -> TitleSkip {
    lock().record()
}

/// The host file to serve for the RomFS path `rel` in the layers' place: the changed title graph while a skip waits
/// for it. `source` is the file the layers would serve (`None`: the game's own). Any thread; the file's reading and
/// writing done with the lock let go.
pub fn served(rel: &str, source: impl FnOnce() -> Option<PathBuf>) -> Option<PathBuf> {
    if !LIVE.load(Ordering::Acquire) || !rel.eq_ignore_ascii_case(GRAPH) {
        return None;
    }
    {
        let mut s = lock();
        if !s.fallback {
            // Let the original graph reach its interactive button wait.
            s.since.get_or_insert_with(Instant::now);
            return None;
        }
        match s.state {
            Some(TitleSkipState::Waiting | TitleSkipState::Changed) => {}
            _ => return None,
        }
        if let Some(f) = &s.file {
            return Some(f.clone());
        }
    }
    let made = change_graph(rel, source);
    let mut s = lock();
    // (another thread's open may have ended the skip, or served its own copy, meanwhile)
    match s.state {
        Some(TitleSkipState::Waiting | TitleSkipState::Changed) => {}
        _ => return None,
    }
    if let Some(f) = &s.file {
        return Some(f.clone());
    }
    match made {
        Ok((file, from)) => {
            host_sys::log::info(&format!(
                "skip title: the title graph ({from}) now goes from its setup straight to the saved-game load"
            ));
            s.state = Some(TitleSkipState::Changed);
            s.file = Some(file.clone());
            s.since = Some(Instant::now());
            Some(file)
        }
        Err(why) => {
            s.end(TitleSkipState::Refused, why);
            None
        }
    }
}

/// The title graph read, changed and written to `modcache/title-skip/`: its path and where it was read from (a mod's
/// file, or the game's, and its size), or why not.
fn change_graph(rel: &str, source: impl FnOnce() -> Option<PathBuf>) -> Result<(PathBuf, String), String> {
    let (bytes, from) = match source() {
        // (no wait at the commit limit for a buffer of 64 KiB or more: a read refused leaves the title as it is)
        Some(p) => (host_sys::alloc::read_file(&p).ok(), p.display().to_string()),
        None => (host_sys::romfs::read(rel, content::ainb::MAX), "the game's".to_owned()),
    };
    let mut bytes = bytes.ok_or("the title graph could not be read")?;
    let from = format!("{from}, {} bytes", bytes.len());
    content::ainb::title::skip_title(&mut bytes).map_err(|why| format!("the title graph was left as it is ({why})"))?;
    let dir = host_sys::paths::dir(host_sys::paths::Dir::Game)
        .map(|g| g.join("modcache").join("title-skip"))
        .ok_or("there is no cache folder for the changed title graph")?;
    let file = dir.join("NormalTitle.module.ainb");
    std::fs::create_dir_all(&dir)
        .and_then(|()| std::fs::write(&file, &bytes))
        .map_err(|_| format!("{} could not be written", file.display()))?;
    Ok((file, from))
}

/// An explicit slot uses the ordinary title graph. At its button wait, pick
/// the card first. Only a successful selection may redirect Continue to load.
/// Returning false leaves the game's normal input processing in control.
pub fn answer_explicit(g: &mut guest::GuestCtx<'_>) -> bool {
    use game_core::{title, title_menu};
    if !LIVE.load(Ordering::Acquire) || !title_menu::waiting(g.x(0)) {
        return false;
    }
    let (slot, quest, record, records) = {
        let s = lock();
        if s.fallback || s.state != Some(TitleSkipState::Waiting) || s.since.is_none() {
            return false;
        }
        let (Some(slot), Some(record)) = (s.slot, s.record) else { return false };
        (slot, s.quest, record, s.records)
    };
    if expired() {
        return false;
    }
    let pick = title::pick(g, quest, record, records, false);
    let mut s = lock();
    if s.state != Some(TitleSkipState::Waiting) {
        return false;
    }
    match pick {
        title::Pick::Picked => {
            let route = |graph: &[u8]| content::ainb::title::continue_route(graph).ok();
            if title_menu::answer_selected(g, route, record) {
                host_sys::log::info(&format!("skip title: slot_{slot:02} is picked: the game loads it"));
                s.state = Some(TitleSkipState::Picked);
                LIVE.store(false, Ordering::Release);
                return true;
            }
            s.end(TitleSkipState::Refused, "the title's Continue button could not be answered");
        }
        title::Pick::Cannot(why) => s.end(TitleSkipState::Refused, format!("slot_{slot:02}: {why}")),
        _ => s.end(TitleSkipState::Refused, "the requested record is not ready at the title"),
    }
    false
}

/// Check before calling the guest setter, including the first ready frame.
fn expired() -> bool {
    let mut s = lock();
    if !matches!(s.state, Some(TitleSkipState::Waiting | TitleSkipState::Changed)) {
        return true;
    }
    let now = Instant::now();
    let Some(deadline) = overdue(now, s.since, s.unready.unwrap_or(now)) else { return false };
    let why = match deadline {
        Deadline::Settle => "the save list did not read its records within 10 s of its first sight",
        Deadline::GiveUp => "the title skip exceeded 90 s",
    };
    let state = if s.state == Some(TitleSkipState::Changed) { TitleSkipState::Failed } else { TitleSkipState::Refused };
    s.end(state, why);
    true
}

/// Once a frame on the main thread: the pick, once the title has started; the game's code called with the lock let go.
pub fn step(caller: &mut impl game_core::call::Caller) {
    if !LIVE.load(Ordering::Acquire) {
        return;
    }
    let (state, slot, quest, record, records, fallback, since) = {
        let s = lock();
        (s.state, s.slot.unwrap_or_default(), s.quest, s.record.unwrap_or_default(), s.records, s.fallback, s.since)
    };
    if expired() {
        return;
    }
    if !fallback && state == Some(TitleSkipState::Waiting) && since.is_some() {
        return; // The title's wait owns an explicit pick.
    }
    let opened = game_core::title::opened();
    match state {
        Some(TitleSkipState::Waiting) if opened => {
            let mut s = lock();
            if s.state == Some(TitleSkipState::Waiting) && s.since.is_none() {
                s.end(TitleSkipState::Refused, "the title started without its graph read through the mods' files");
            }
        }
        Some(TitleSkipState::Changed) => {
            let pick = if opened {
                game_core::title::pick(caller, quest, record, records, fallback)
            } else {
                game_core::title::Pick::NotYet
            };
            let mut s = lock();
            if s.state != Some(TitleSkipState::Changed) {
                return;
            }
            match pick {
                game_core::title::Pick::Picked => {
                    host_sys::log::info(&format!("skip title: slot_{slot:02} is picked: the game loads it"));
                    s.unready = None;
                    s.state = Some(TitleSkipState::Picked);
                    LIVE.store(false, Ordering::Release);
                }
                game_core::title::Pick::FellBack { record, master_quest } => {
                    let (to, path) = fell_back(s.save.as_deref(), master_quest, record);
                    host_sys::log::info(&format!(
                        "skip title: the newest save the files chose, slot_{slot:02}, is not a save the title's list \
                         can load (no usable record, or the other quest's); the newest save, slot_{to:02}, is picked \
                         in its place (the skip's slot is now {to})"
                    ));
                    // (the skip names the save it starts, not the one it was asked for)
                    s.slot = Some(to);
                    s.save = path;
                    s.unready = None;
                    s.state = Some(TitleSkipState::Picked);
                    LIVE.store(false, Ordering::Release);
                }
                game_core::title::Pick::Unready => {
                    s.unready.get_or_insert_with(Instant::now);
                }
                game_core::title::Pick::Cannot(why) => {
                    s.unready = None;
                    // (a slot asked for names itself; the automatic start has no slot asked for to name, its slot
                    // being only the files' newest choice, so a reason with no slot asked for -- the automatic
                    // start's, or this build's missing functions when the pick was for no slot -- is prefixed with
                    // none. `fallback` is that none: only the automatic start sets it)
                    let why = if fallback { why.to_owned() } else { format!("slot_{slot:02}: {why}") };
                    s.end(TitleSkipState::Failed, why);
                }
                game_core::title::Pick::NotYet => {}
            }
        }
        _ => {}
    }
}

/// Which of the pick's deadlines ran out.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Deadline {
    /// [`GIVE_UP`] from the changed graph's serving.
    GiveUp,
    /// [`SETTLE`] from the list's first sight, still reading.
    Settle,
}

/// The deadline a list still reading its records has passed at `now`, if any: the earlier of [`GIVE_UP`] from the
/// changed graph's serving (`since`) and [`SETTLE`] from the list's first sight (`unready`), so a list first seen late
/// never holds the changed graph past the 90 s (BeanBot L6).
fn overdue(now: Instant, since: Option<Instant>, unready: Instant) -> Option<Deadline> {
    let give_up = since.map(|t| (t + GIVE_UP, Deadline::GiveUp));
    let (at, which) = give_up.into_iter().chain([(unready + SETTLE, Deadline::Settle)]).min_by_key(|(at, _)| *at)?;
    (now >= at).then_some(which)
}

/// The newest save, `slot_NN`, and its file, that a fell-back pick landed on (the automatic start's fallback, never
/// a slot the launcher asked for): the folder of `record` in the list's quest (the save slots mod's numbering) and
/// its `progress.sav`, beside the files' newest save's.
fn fell_back(save: Option<&Path>, master_quest: bool, record: u32) -> (u32, Option<PathBuf>) {
    let slot = save_start::file_slot(master_quest, record);
    let path = save
        .and_then(Path::parent)
        .and_then(Path::parent)
        .map(|profile| profile.join(format!("slot_{slot:02}")).join("progress.sav"));
    (slot, path)
}

/// Back to no skip (the tests').
pub fn reset() {
    *lock() = Skip::default();
    LIVE.store(false, Ordering::Release);
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The skip is one for the process and the tests run side by side: held by each test that asks for or resets it.
    static SKIP_TESTS: Mutex<()> = Mutex::new(());

    fn saves(name: &str, slots: &[(&str, bool)]) -> PathBuf {
        let root = std::env::temp_dir().join(format!("longshot-title-skip-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let p = root.join("save").join(save_start::ACCOUNT);
        for (i, (slot, caption)) in slots.iter().enumerate() {
            std::fs::create_dir_all(p.join(slot)).unwrap();
            std::fs::write(p.join(slot).join("progress.sav"), b"x").unwrap();
            if *caption {
                std::fs::write(p.join(slot).join("caption.sav"), b"x").unwrap();
            }
            // (each later slot of the list the newer: its time set a second on)
            let t = std::time::SystemTime::UNIX_EPOCH + Duration::from_secs(1_000_000 + i as u64);
            std::fs::File::options()
                .write(true)
                .open(p.join(slot).join("progress.sav"))
                .unwrap()
                .set_modified(t)
                .unwrap();
        }
        root
    }

    #[test]
    fn only_canonical_slots_of_the_mounted_account_can_start() {
        let root = saves("mounted", &[("slot_24", true), ("slot_024", true)]);
        let other = root.join("save/other/slot_04");
        std::fs::create_dir_all(&other).unwrap();
        for name in ["caption.sav", "progress.sav"] {
            std::fs::write(other.join(name), b"x").unwrap();
        }
        assert_eq!(
            choose_in(&root, None, true).unwrap().1,
            root.join("save").join(save_start::ACCOUNT).join("slot_24/progress.sav")
        );
        assert!(choose_in(&root, Some(4), true).is_err());
        assert_eq!(save_start::slot_number("slot_024"), None);
        assert_eq!(save_start::slot_number("slot_6"), None);
        assert_eq!(save_start::slot_number("SLOT_24"), cfg!(windows).then_some(24));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn the_newest_loadable_save_is_chosen() {
        let root = saves("newest", &[("slot_01", true), ("slot_03", true), ("slot_04", false), ("slot_07", true)]);
        let (n, path) = choose(&root, None).unwrap();
        assert_eq!(n, 3, "slot_04 has no caption, slot_07 is Master Quest's");
        assert!(path.ends_with("slot_03/progress.sav"));
        assert_eq!(choose(&root, Some(1)).unwrap().0, 1, "a slot asked for");
        assert!(choose(&root, Some(4)).unwrap_err().contains("slot_04"));
        assert!(choose(&root, Some(2)).is_err());
        let _ = std::fs::remove_dir_all(&root);
    }

    /// The save slots mod's folders are slots by its numbering: `slot_26` is the normal quest's record 13 and
    /// `slot_13` Master Quest's record 6, so the title skip can start in a save past the game's six. A folder the mod
    /// does not number is still refused.
    #[test]
    fn a_save_slots_folder_names_the_record_save_slots_numbers() {
        let root = saves(
            "slots-folders",
            &[("slot_05", true), ("slot_13", true), ("slot_26", true), ("slot_28", true), ("slot_100", true)],
        );
        let dir = root.join("save").join(save_start::ACCOUNT);
        assert_eq!(loadable(&dir.join("slot_26")), Some(13), "slot_26 is the normal quest's record 13");
        assert_eq!(
            loadable(&dir.join("slot_28")),
            Some(14),
            "slot_28 is the normal quest's record 14 (HOS_START_SLOT=28)"
        );
        assert_eq!(loadable(&dir.join("slot_13")), Some(6), "slot_13 is Master Quest's record 6");
        assert_eq!(loadable(&dir.join("slot_05")), Some(5), "the game's own slot is its own record");
        assert_eq!(loadable(&dir.join("slot_100")), None, "past slot_99: no slot");
        let _ = std::fs::remove_dir_all(&root);
    }

    /// The game's own six slots are chosen as they were, and without save slots' numbering (the mod off) a folder past
    /// them, or one that is no slot, is refused.
    #[test]
    fn the_game_s_own_six_and_no_slot_beside_them() {
        let root = saves("slots-own", &[("slot_05", true), ("slot_06", true), ("slot_26", true), ("slot_100", true)]);
        assert_eq!(choose(&root, Some(5)).unwrap().0, 5, "a slot the game has");
        assert!(choose(&root, Some(6)).is_err(), "Master Quest's own folder: the list's six do not hold it");
        assert!(choose(&root, Some(26)).is_err(), "save slots off: no record 13 for the title to pick");
        assert!(choose(&root, Some(100)).is_err(), "no slot");
        let _ = std::fs::remove_dir_all(&root);
    }

    /// With save slots' folders this run, the newest save of the normal quest is chosen (each of its 50 records has a
    /// caption heap, #3509), and a folder asked for past the game's six is taken; with them off, the game's own six
    /// alone, so `slot_28` is refused as main refused it.
    #[test]
    fn choose_over_the_save_slots_folders() {
        let root = saves(
            "choose-slots",
            &[("slot_01", true), ("slot_24", true), ("slot_26", true), ("slot_27", false), ("slot_28", true)],
        );
        assert_eq!(choose_in(&root, None, true).unwrap().0, 28, "record 14, the newest: past the game's 13 heaps");
        assert_eq!(choose_in(&root, Some(26), true).unwrap().0, 26, "a folder asked for, record 13");
        assert_eq!(choose_in(&root, Some(1), true).unwrap().0, 1);
        assert!(choose_in(&root, Some(27), true).is_err(), "no caption: no record on the list");
        assert_eq!(choose_in(&root, None, false).unwrap().0, 1, "the mod off: the game's own slots alone");
        assert!(choose_in(&root, Some(28), false).is_err(), "the mod off: slot_28 is no slot");
        let _ = std::fs::remove_dir_all(&root);
    }

    /// #3509: a save slots folder is wired as the quest and record it numbers, not its folder number: `slot_24` starts
    /// the normal quest's record 12, the pick given the list's fifty records, and `slot_26` its record 13 (the mod gives
    /// it a caption heap); `slot_13` (Master Quest's record 6) is a record the list cannot show, so a slot asked for
    /// there is refused, never another.
    /// (The loader's scan is one for the process, so [`skip_in`] takes the run's slots.)
    #[test]
    fn a_save_slots_folder_is_wired_as_its_quest_and_record() {
        let _skip = SKIP_TESTS.lock().unwrap_or_else(PoisonError::into_inner);
        reset();
        host_sys::fake::reset();
        host_sys::fake::set_build("test", game_core::layout::title::BUILD);
        game_core::locations::fake::set(
            game_core::locations::Location::saves_manager,
            game_core::title::fake::CAPTIONS_SLOT,
        );
        game_core::locations::fake::set(
            game_core::locations::Location::title_blackboardHolder,
            game_core::title::fake::BLACKBOARD_SLOT,
        );
        let root = saves("wired-normal", &[("slot_02", true), ("slot_24", true), ("slot_26", true)]);
        let got = skip_in(&root, Ok(Some(24)), true);
        assert_eq!(got.state, TitleSkipState::Waiting);
        assert_eq!(got.slot, Some(24));
        {
            let s = lock();
            assert_eq!(s.quest, Some(false), "slot_24 is the normal quest's");
            assert_eq!(s.record, Some(12), "slot_24 is record 12, not slot 24");
            assert_eq!(s.records, save_start::SLOTS_PER_QUEST, "the list's fifty records");
            assert!(s.save.as_ref().is_some_and(|p| p.ends_with("slot_24/progress.sav")));
        }
        reset();
        let got = skip_in(&root, Ok(Some(26)), true);
        assert_eq!((got.state, got.slot), (TitleSkipState::Waiting, Some(26)), "record 13: past the game's 13 heaps");
        assert_eq!(lock().record, Some(13));
        reset();
        let _ = std::fs::remove_dir_all(&root);
        let root = saves("wired-mq", &[("slot_00", true), ("slot_13", true)]);
        let got = skip_in(&root, Ok(Some(13)), true);
        assert_eq!((got.state, got.slot), (TitleSkipState::Refused, Some(13)), "Master Quest's record 6: refused");
        reset();
        let _ = std::fs::remove_dir_all(&root);
        // (the mod off: the game's own six Normal folders)
        let root = saves("wired-off", &[("slot_05", true)]);
        assert_eq!(skip_in(&root, Ok(Some(5)), false).slot, Some(5));
        {
            let s = lock();
            assert_eq!(s.quest, Some(false), "the original six folders still belong to Normal");
            assert_eq!(s.record, Some(5));
            assert_eq!(s.records, SLOTS, "the game's own six records");
        }
        reset();
        let _ = std::fs::remove_dir_all(&root);
        host_sys::fake::reset();
    }

    /// #3509 (BeanBot L1): the title's graph is changed for good once served, so a skip whose pick could find no save
    /// on the title's list is refused before it, the title left as it is: a profile of Master Quest's saves alone (the
    /// title's list is the normal quest's). Nothing is served.
    #[test]
    fn no_save_the_list_can_show_leaves_the_title() {
        let _skip = SKIP_TESTS.lock().unwrap_or_else(PoisonError::into_inner);
        host_sys::fake::reset();
        host_sys::fake::set_build("test", game_core::layout::title::BUILD);
        game_core::locations::fake::set(
            game_core::locations::Location::saves_manager,
            game_core::title::fake::CAPTIONS_SLOT,
        );
        game_core::locations::fake::set(
            game_core::locations::Location::title_blackboardHolder,
            game_core::title::fake::BLACKBOARD_SLOT,
        );
        for (name, folders, asked) in [
            ("mq-asked", &[("slot_07", true), ("slot_13", true)][..], Some(13)),
            ("mq-newest", &[("slot_07", true), ("slot_13", true)][..], None),
        ] {
            reset();
            let root = saves(name, folders);
            let why = choose_in(&root, asked, true).expect_err(name);
            assert!(why.contains("the title stays"), "{name}: {why}");
            let got = skip_in(&root, Ok(asked), true);
            assert_eq!(got.state, TitleSkipState::Refused, "{name}: refused before the graph changes");
            assert_eq!(served("Sequence/NormalTitle.module.ainb", || None), None, "{name}: the game's graph");
            let _ = std::fs::remove_dir_all(&root);
        }
        // (#3509, BeanBot L2 on #3635: a save the list can show beside it changes nothing for a slot asked for: it is
        // that save or none, the title stays; the automatic start goes on, in the newest it can show, and may fall back)
        reset();
        let root = saves("mq-beside", &[("slot_04", true), ("slot_13", true)]);
        let got = skip_in(&root, Ok(Some(13)), true);
        assert_eq!(got.state, TitleSkipState::Refused, "slot_13 (Master Quest) asked for: refused, not slot_04");
        assert_eq!(got.slot, Some(13));
        assert!(got.why.is_some_and(|w| w.contains("never swapped")));
        assert_eq!(served("Sequence/NormalTitle.module.ainb", || None), None, "the game's graph");
        reset();
        let got = skip_in(&root, Ok(None), true);
        assert_eq!((got.state, got.slot), (TitleSkipState::Waiting, Some(4)), "no slot asked: the newest it can show");
        assert!(lock().fallback, "the automatic start may fall back");
        reset();
        assert_eq!(skip_in(&root, Ok(Some(4)), true).state, TitleSkipState::Waiting);
        assert!(!lock().fallback, "a slot asked for may not");
        assert_eq!(served(GRAPH, || panic!("unconfirmed card bypassed title")), None);
        assert_eq!(state().state, TitleSkipState::Waiting);
        reset();
        let _ = std::fs::remove_dir_all(&root);
        host_sys::fake::reset();
    }

    #[test]
    fn a_missing_screenshot_leaves_the_title_wait_unanswered() {
        use game_core::{locations, title::fake::REC};
        use host_sys::fake;
        let _skip = SKIP_TESTS.lock().unwrap_or_else(PoisonError::into_inner);
        reset();
        let set = game_core::title::fake::game_with(true, &[(0, 2), (1, 13)], false);
        let root = saves("explicit-picture", &[("slot_02", true), ("slot_26", true)]);
        assert_eq!(skip_in(&root, Ok(Some(26)), true).state, TitleSkipState::Waiting);
        assert_eq!(served(GRAPH, || panic!("must use the interactive graph")), None);
        fake::write_u64(REC + 0x400 + 240, u64::MAX);
        let node = 0x8600_0000;
        let graph = node + 0x400;
        fake::map(node, 0x1000);
        locations::fake::set(locations::Location::title_waitNodeVtable, node + 0x300);
        fake::write_u64(node, node + 0x300);
        fake::write_u64(node + 8, node + 0x100);
        fake::write_u64(node + 0x110, node + 0x200);
        fake::write_u64(node + 0x210, graph);
        fake::write_u32(graph, 0x2042_4941);
        fake::write_u32(graph + 0x24, 0x100);
        fake::write(graph + 0x100, b"NormalTitle.module\0");
        let mut raw = guest::Ctx::zeroed();
        raw.x[0] = node + 32;
        raw.x[31] = game_core::title::fake::STACK + 0x8000;
        assert!(!answer_explicit(&mut guest::GuestCtx::new(&mut raw)));
        assert_eq!(state().state, TitleSkipState::Refused);
        assert_eq!(set.get(), None);
        assert_eq!(raw.x[0], node + 32);
        reset();
        let set = game_core::title::fake::game_with(true, &[(0, 2)], true);
        assert_eq!(skip_in(&root, Ok(Some(2)), false).state, TitleSkipState::Waiting);
        let quest = lock().quest;
        assert!(matches!(
            game_core::title::pick(&mut guest::GuestCtx::new(&mut raw), quest, 2, SLOTS, false),
            game_core::title::Pick::Cannot(_)
        ));
        assert_eq!(set.get(), None, "Master Quest's slot 2 is folder 08");
        std::fs::remove_dir_all(root).unwrap();
        reset();
        fake::reset();
    }

    /// #3509 (BeanBot L2 on #3635, at [`step`]): the graph already changed, so a slot asked for whose record the
    /// list cannot load ends `failed` with no selection written and its slot unchanged — never another save in its
    /// place — where the automatic start (`fallback`) on the same list picks the newest usable save and the skip
    /// renames its slot to it (the newest save, slot_02). The list is `game_core::title::fake`'s: slot 2 usable,
    /// record 13's save heapless; the skip is set to `changed` as the graph's serving left it.
    #[test]
    fn step_never_swaps_a_slot_asked_for_but_falls_back_for_the_automatic_start() {
        let _skip = SKIP_TESTS.lock().unwrap_or_else(PoisonError::into_inner);
        fn changed(fallback: bool) {
            reset();
            let mut s = lock();
            s.state = Some(TitleSkipState::Changed);
            s.slot = Some(26);
            s.quest = Some(false);
            s.record = Some(13);
            s.records = save_start::SLOTS_PER_QUEST;
            s.fallback = fallback;
            s.save = Some(PathBuf::from("/saves/save/0123/slot_26/progress.sav"));
            s.since = Some(Instant::now());
            LIVE.store(true, Ordering::Release);
        }
        fn heapless13() {
            let rec = game_core::title::fake::REC + 0x400;
            host_sys::fake::write(rec + 640, &[0xfd]);
            host_sys::fake::write_u64(rec + 240, u64::MAX);
        }
        fn run_step() {
            let mut raw = guest::Ctx::zeroed();
            raw.x[31] = game_core::title::fake::STACK + 0x8000;
            super::step(&mut guest::GuestCtx::new(&mut raw));
        }
        for settle in [true, false] {
            let set = game_core::title::fake::game_with(true, &[(0, 13)], false);
            changed(false);
            if settle {
                lock().unready = Some(Instant::now() - SETTLE);
            } else {
                lock().since = Some(Instant::now() - GIVE_UP);
            }
            run_step();
            assert_eq!(set.get(), None, "a late selection must never be written");
            assert_eq!(state().state, TitleSkipState::Failed);
        }
        // (a slot asked for: record 13 heapless on the list, slot 2 usable beside it)
        let set = game_core::title::fake::game_with(true, &[(0, 2), (1, 13)], false);
        heapless13();
        changed(false);
        run_step();
        assert_eq!(state().state, TitleSkipState::Failed, "a slot asked for, unusable at the pick: failed");
        assert_eq!(set.get(), None, "no selection written");
        {
            let s = lock();
            assert_eq!(s.slot, Some(26), "the slot asked for unchanged");
            assert!(s.save.as_ref().is_some_and(|p| p.ends_with("slot_26/progress.sav")), "its save unchanged");
            assert!(s.why.as_ref().is_some_and(|w| w.starts_with("slot_26:")), "the asked slot names the failure");
        }
        // (no slot asked, the same list: the newest usable save is picked and named instead)
        let set = game_core::title::fake::game_with(true, &[(0, 2), (1, 13)], false);
        heapless13();
        changed(true);
        run_step();
        assert_eq!(state().state, TitleSkipState::Picked, "the automatic start falls back");
        assert_eq!(
            set.get(),
            Some((2, u64::from(game_core::layout::title::SELECTED_SAVE))),
            "SelectedSavePathIndex = 2, the newest usable"
        );
        {
            let s = lock();
            assert_eq!(s.slot, Some(2), "the skip names the newest save, slot_02, not the files' slot_26");
            assert!(s.save.as_ref().is_some_and(|p| p.ends_with("slot_02/progress.sav")));
        }
        reset();
        host_sys::fake::reset();
    }

    /// #3509: with save slots giving every record of the normal quest a caption heap, a save past the game's 13 is one
    /// the title's list shows: a lone imported `slot_26` (record 13), asked for or the newest, starts; the title is no
    /// longer left for it.
    #[test]
    fn a_save_past_the_game_s_thirteen_records_starts() {
        let _skip = SKIP_TESTS.lock().unwrap_or_else(PoisonError::into_inner);
        host_sys::fake::reset();
        host_sys::fake::set_build("test", game_core::layout::title::BUILD);
        game_core::locations::fake::set(
            game_core::locations::Location::saves_manager,
            game_core::title::fake::CAPTIONS_SLOT,
        );
        game_core::locations::fake::set(
            game_core::locations::Location::title_blackboardHolder,
            game_core::title::fake::BLACKBOARD_SLOT,
        );
        for (name, folders, asked, start) in [
            ("past-13-asked", &[("slot_26", true)][..], Some(26), 26),
            ("past-13-newest", &[("slot_26", true), ("slot_28", true)][..], None, 28),
            ("past-13-last", &[("slot_00", true), ("slot_98", true)][..], None, 98),
        ] {
            reset();
            let root = saves(name, folders);
            assert_eq!(choose_in(&root, asked, true).map(|c| c.0), Ok(start), "{name}");
            let got = skip_in(&root, Ok(asked), true);
            assert_eq!((got.state, got.slot), (TitleSkipState::Waiting, Some(i64::from(start))), "{name}");
            let _ = std::fs::remove_dir_all(&root);
        }
        reset();
        host_sys::fake::reset();
    }

    /// #3509 (BeanBot L6): a list still reading gives up at the earlier of [`SETTLE`] from its first sight and
    /// [`GIVE_UP`] from the changed graph's serving, and says which.
    #[test]
    fn a_list_still_reading_gives_up_at_the_earlier_deadline() {
        let t0 = Instant::now();
        let s = |secs| t0 + Duration::from_secs(secs);
        // (seen at once: the 10 s go first)
        assert_eq!(overdue(s(9), Some(t0), t0), None);
        assert_eq!(overdue(s(10), Some(t0), t0), Some(Deadline::Settle));
        // (first seen at 89 s: the 90 s go first, not 99 s)
        assert_eq!(overdue(s(89), Some(t0), s(89)), None);
        assert_eq!(overdue(s(90), Some(t0), s(89)), Some(Deadline::GiveUp));
        assert_eq!(overdue(s(95), Some(t0), s(89)), Some(Deadline::GiveUp));
        // (no serving time known: the 10 s alone)
        assert_eq!(overdue(s(99), None, s(89)), Some(Deadline::Settle));
    }

    /// A fell-back pick names the save it starts: the folder of the loaded record in the list's quest, and its
    /// `progress.sav` beside the asked save's.
    #[test]
    fn a_fell_back_pick_names_the_save_it_loaded() {
        let asked = Path::new("/saves/save/0123/slot_26/progress.sav");
        assert_eq!(
            fell_back(Some(asked), false, 4),
            (4, Some(PathBuf::from("/saves/save/0123/slot_04/progress.sav"))),
            "the normal quest's record 4 is folder slot_04"
        );
        assert_eq!(
            fell_back(Some(asked), false, 13),
            (26, Some(PathBuf::from("/saves/save/0123/slot_26/progress.sav"))),
            "the normal quest's record 13 is folder slot_26"
        );
        assert_eq!(fell_back(Some(asked), true, 4).0, 10, "Master Quest's record 4 is folder slot_10");
        assert_eq!(fell_back(None, false, 4), (4, None), "no save path: no file");
    }

    #[test]
    fn another_build_or_no_save_is_refused_and_a_later_ask_keeps_the_first() {
        let _skip = SKIP_TESTS.lock().unwrap_or_else(PoisonError::into_inner);
        let root = saves("none", &[]);
        assert!(choose(&root, None).is_err());
        let _ = std::fs::remove_dir_all(&root);
        reset();
        host_sys::fake::reset();
        // (another game build: refused, whatever the saves)
        host_sys::fake::set_build("test", "0000000000000000000000000000000000000000");
        assert!(skip().why.unwrap().contains("game build"), "another build");
        reset();
        host_sys::fake::set_build("test", game_core::layout::title::BUILD);
        let first = skip();
        assert_eq!(first.state, TitleSkipState::Refused);
        assert!(first.why.is_some());
        assert_eq!(skip().state, TitleSkipState::Refused, "one skip a run");
        assert_eq!(served("Sequence/NormalTitle.module.ainb", || None), None, "nothing served");
        reset();
        assert_eq!(state().state, TitleSkipState::None);
    }

    /// The launcher's slot with Skip title screen off starts no skip: the profile keeps the save a player last picked
    /// for every run, and a player with the row off sees the title screen.
    #[test]
    fn a_launcher_slot_with_the_toggle_off_arms_no_skip() {
        let _skip = SKIP_TESTS.lock().unwrap_or_else(PoisonError::into_inner);
        reset();
        host_sys::fake::reset();
        host_sys::fake::set_build("test", game_core::layout::title::BUILD);
        host_sys::fake::set_switch(save_start::SWITCH, "2");
        arm(false);
        assert_eq!(state().state, TitleSkipState::None, "the row off: no skip, whatever the launcher's slot");
        arm(true);
        assert_ne!(state().state, TitleSkipState::None, "the row on: the skip is asked for");
        reset();
        host_sys::fake::reset();
    }
}
