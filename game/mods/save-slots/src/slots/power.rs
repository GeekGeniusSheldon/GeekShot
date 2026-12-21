//! Validate autosave destinations for the power menu before asking the game to write.
use super::*;
use game_core::call::{Caller, OwnThread};
use game_core::layout::session::{SAVE_JOB, SAVE_JOB_BUSY, SAVE_JOB_STATE};
use game_core::save_now::{Check, Failure, ready_manager as manager};
use std::io::Read;

#[derive(Clone, Copy, PartialEq, Eq)]
#[repr(u8)]
enum SaveKind {
    Manual = 0,
    Automatic = 1,
}

impl SaveKind {
    fn read(record: u64) -> Option<Self> {
        match mem::read::<u8>(record, l::REC_AUTOSAVE)? {
            0 => Some(Self::Manual),
            1 => Some(Self::Automatic),
            _ => None,
        }
    }
}

fn scratch(caller: &OwnThread) -> Check<u64> {
    caller
        .stack_pointer()
        .and_then(|v| v.checked_sub(l::FRAME_BELOW))
        .map(|v| v & !15)
        .ok_or_else(|| "no guest stack".into())
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) struct IdleJob {
    manager: u64,
    job: u64,
    policy: AutoReq,
}

impl IdleJob {
    fn current(caller: &mut OwnThread) -> Check<Self> {
        let manager = manager(caller)?;
        let job = SAVE_JOB.read_ptr(manager).ok_or("save job unavailable")?;
        let state = SAVE_JOB_STATE.read(job).ok_or("save job state unavailable")?;
        if state & SAVE_JOB_BUSY != 0 {
            return Err(Failure::Pending);
        }
        let window = mem::read::<u32>(job, l::REQ_WINDOW).ok_or("autosave window unavailable")?;
        if SAVE_JOB.read_ptr(manager) != Some(job) || SAVE_JOB_STATE.read(job) != Some(state) {
            return Err("save job changed".into());
        }
        let flags = state.to_le_bytes()[1];
        let policy = AutoReq { near_place: flags & l::REQ_NEAR_PLACE != 0, window };
        Ok(Self { manager, job, policy })
    }
}

/// Whether an autosave asked for now has a safe slot, by the active quest, reuse policy and autosave limit.
pub fn preflight(caller: &mut OwnThread) -> Check<()> {
    let mgr = caption_manager();
    if !ready(mgr) {
        return Err("caption manager unavailable".into());
    }
    let (slot, job) = choose_slot(caller, mgr, config::slot_count(), config::auto_limit())?;
    validate(mgr, slot)?;
    if caption_manager() != mgr || IdleJob::current(caller)? != job {
        return Err("save state changed during selection".into());
    }
    Ok(())
}

pub(super) fn choose_slot(caller: &mut OwnThread, mgr: u64, n: i32, auto_limit: i32) -> Check<(i32, IdleJob)> {
    let job = IdleJob::current(caller)?;
    let sp = scratch(caller)?;
    let now = Now {
        place: place_now(caller, sp).ok_or("missing place")?,
        date: clock_now(caller, sp).ok_or("missing clock")?,
    };
    let choice = auto_choice(mgr, n as usize, job.policy, &now, auto_limit, n > l::GAME_SLOTS, |rec| {
        call::at_sp(caller, Location::saves_dateLater, sp, &[rec]).ok().map(|r| r & 1 != 0)
    })
    .ok_or("chooser unavailable")?;
    Ok((choice.slot, job))
}

/// Check the live record and the mounted files: at the request, and again when the game's chooser runs.
pub(super) fn validate(mgr: u64, slot: i32) -> Check<()> {
    let n = config::slot_count();
    if n > l::GAME_SLOTS && !config::slots_at_boot() {
        return Err("caption manager not ready".into());
    }
    let (file, existing) = destination(mgr, slot, n)?;
    host_sys::files::with_save_root(|root| check_folder(root, file, existing)).ok_or("no save mount")?
}

/// The folder number of `slot`, and whether the list has an autosave there. A manual save's is refused.
pub(super) fn destination(mgr: u64, slot: i32, n: i32) -> Check<(u32, bool)> {
    let master = match mem::read::<u8>(mgr, l::MGR_MQ_MODE) {
        Some(0) => false,
        Some(1) => true,
        _ => return Err("unknown quest".into()),
    };
    let (num, ptrs) = active_array(mgr).ok_or("missing caption array")?;
    if !ready(mgr) || num != n as u32 || !(l::GAME_SLOTS..=l::MAX_SLOTS).contains(&n) {
        return Err("caption manager not ready".into());
    }
    if !(0..n).contains(&slot) {
        return Err(Failure::NoSlot("no eligible slot"));
    }
    if picked() == slot {
        return Err(Failure::NoSlot("slot reserved for a manual save"));
    }
    let logical = slot as u32;
    let record = refresh_record(ptrs, u64::from(num), logical).ok_or("no caption record")?;
    if !has_caption_heap(record) {
        return Err(Failure::NoSlot("no caption heap"));
    }
    let mut existing = false;
    for i in 0..u64::from(num) {
        let r = mem::read_ptr(ptrs, i * 8).ok_or("missing record")?;
        if mem::read::<u8>(r, l::REC_USABLE).ok_or("unreadable record")? & 1 == 0 {
            continue;
        }
        if mem::read::<u32>(r, l::REC_SLOT).ok_or("missing slot")? == logical {
            if existing || record != r || SaveKind::read(r) != Some(SaveKind::Automatic) {
                return Err(Failure::NoSlot("manual or ambiguous slot"));
            }
            existing = true;
        }
    }
    Ok((crate::files::file_slot(master, logical), existing))
}

/// The bytes of a caption before its picture.
const CAPTION_HEADER: u64 = 1392;

fn check_folder(root: &Path, file: u32, existing: bool) -> Check<()> {
    let dir = root.join(format!("slot_{file:02}"));
    if existing {
        if !dir.symlink_metadata().is_ok_and(|stat| stat.is_dir()) {
            return Err("unexpected slot directory".into());
        }
        for name in ["caption.sav", "progress.sav"] {
            let stat = dir.join(name).symlink_metadata().map_err(|_| "missing slot file")?;
            if !stat.is_file() || stat.len() == 0 || stat.len() > 4 * 1024 * 1024 {
                return Err("invalid slot file".into());
            }
        }
        if caption_kinds(&dir).map_err(|_| "unreadable caption")? != [(SaveKind::Automatic as u32).to_le_bytes()] {
            return Err("disk record is not an autosave".into());
        }
        return Ok(());
    }
    match dir.symlink_metadata() {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
        // (a first write that failed or a partial copy, which the game lists as free)
        Ok(stat) if stat.is_dir() && !holds_save(&dir) => Ok(()),
        _ => Err("occupied or unavailable folder".into()),
    }
}

/// Whether both of a save's files are there and its caption reads as one. A file that cannot be read counts as there.
fn holds_save(dir: &Path) -> bool {
    let some = |name: &str| match dir.join(name).symlink_metadata() {
        Ok(stat) => !stat.is_file() || stat.len() > 0,
        Err(e) => e.kind() != std::io::ErrorKind::NotFound,
    };
    some("progress.sav") && some("caption.sav") && !matches!(caption_kinds(dir), Ok(kinds) if kinds.is_empty())
}

/// The kind words (manual or automatic) in the slot's caption: one in a whole caption, none in a cut one.
fn caption_kinds(dir: &Path) -> std::io::Result<Vec<[u8; 4]>> {
    let mut header = Vec::new();
    std::fs::File::open(dir.join("caption.sav"))?.take(CAPTION_HEADER).read_to_end(&mut header)?;
    if (header.len() as u64) < CAPTION_HEADER {
        return Ok(Vec::new());
    }
    let key = game_core::flags::hash(b"CaptionData.IsAutoSave").to_le_bytes();
    Ok(header.windows(8).filter(|b| b[..4] == key).map(|b| [b[4], b[5], b[6], b[7]]).collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn caption(kind: Option<SaveKind>) -> Vec<u8> {
        let mut bytes = vec![0; CAPTION_HEADER as usize + 64];
        if let Some(kind) = kind {
            bytes[16..20].copy_from_slice(&game_core::flags::hash(b"CaptionData.IsAutoSave").to_le_bytes());
            bytes[20..24].copy_from_slice(&(kind as u32).to_le_bytes());
        }
        bytes
    }

    /// A folder of this test's own, with no slot in it.
    fn root(test: &str) -> std::path::PathBuf {
        let root = std::env::temp_dir().join(format!("longshot-power-{test}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        root
    }

    #[test]
    fn a_free_slot_s_leftover_folder_is_taken_only_without_a_save_in_it() {
        let root = root("free");
        let free = || check_folder(&root, 2, false);
        assert_eq!(free(), Ok(()), "no folder");
        let dir = root.join("slot_02");
        std::fs::create_dir(&dir).unwrap();
        assert_eq!(free(), Ok(()), "an empty folder");
        let put = |name: &str, bytes: &[u8]| std::fs::write(dir.join(name), bytes).unwrap();
        put("progress.sav", b"half");
        assert_eq!(free(), Ok(()), "no caption");
        put("caption.sav", b"");
        assert_eq!(free(), Ok(()), "an empty caption");
        put("caption.sav", &caption(Some(SaveKind::Manual))[..100]);
        assert_eq!(free(), Ok(()), "a cut caption");
        for kind in [SaveKind::Manual, SaveKind::Automatic] {
            put("caption.sav", &caption(Some(kind)));
            assert!(free().is_err(), "a whole save the game has not listed");
        }
        put("progress.sav", b"");
        assert_eq!(free(), Ok(()), "a caption alone");
        std::fs::remove_dir_all(&dir).unwrap();
        std::fs::write(&dir, b"x").unwrap();
        assert!(free().is_err(), "not a folder");
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn only_a_whole_autosave_is_replaced() {
        let root = root("existing");
        let dir = root.join("slot_02");
        std::fs::create_dir(&dir).unwrap();
        std::fs::write(dir.join("progress.sav"), b"progress").unwrap();
        for (bytes, ok) in [
            (caption(Some(SaveKind::Automatic)), true),
            (caption(Some(SaveKind::Manual)), false),
            (caption(None), false),
            (b"cut".to_vec(), false),
        ] {
            std::fs::write(dir.join("caption.sav"), bytes).unwrap();
            assert_eq!(check_folder(&root, 2, true).is_ok(), ok);
        }
        std::fs::remove_dir_all(&root).unwrap();
    }
}
