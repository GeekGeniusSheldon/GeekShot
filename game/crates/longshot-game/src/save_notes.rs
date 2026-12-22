//! The game's save moments, told to the mods' storage ([`api::storage::StorageNotes`]): the save request from
//! game-core's save trace, and what the host's file system (`host/nn_fs.c`) saw the game do to the save slots.
//!
//! Without these the storage never heard a save: `storage.save` was never written, `storage.save.slot` stayed null,
//! and the undo journal never learnt of saves or loads.

use std::sync::{Mutex, PoisonError};

use api::storage::{Note, SaveWriteKind, StorageNotes, slot_of};

/// The storage's notes, set each time the API's services are made; before that the notes are dropped (no mod's store
/// is open yet, so none would be wanted).
static NOTES: Mutex<Option<StorageNotes>> = Mutex::new(None);

/// The host opened a saved game's progress file for reading.
pub const READ: i32 = 1;
/// The host created a slot folder.
pub const CREATED: i32 = 3;
/// The host removed a slot folder.
pub const DELETED: i32 = 4;
/// The host opened progress through a path that could belong to another slot.
pub const UNKNOWN_LOAD: i32 = 5;

/// The host opened `progress.sav` for writing.
pub const GAME_SAVE_WRITE_STARTED: i32 = 1;
/// The host wrote and closed `progress.sav` successfully.
pub const GAME_SAVE_WRITE_STAGED: i32 = 2;
/// The host published matching progress and caption files.
pub const GAME_SAVE_WRITE_PUBLISHED: i32 = 3;
/// The host discarded a write or could no longer pair its files.
pub const GAME_SAVE_WRITE_DISCARDED: i32 = 4;

/// Sets where the notes go (when the services are made).
pub fn set(notes: StorageNotes) {
    *NOTES.lock().unwrap_or_else(PoisonError::into_inner) = Some(notes);
}

fn notes() -> Option<StorageNotes> {
    NOTES.lock().unwrap_or_else(PoisonError::into_inner).clone()
}

/// The game asked for a save. The writer may still decline it.
pub fn request() {
    let mount = host_sys::files::save_mount();
    if mount != 0
        && let Some(notes) = notes()
    {
        notes.note_on(Note::Request, mount);
    }
}

/// The power menu's request was withdrawn before the game wrote anything for it.
pub fn withdrawn() {
    if let Some(notes) = notes() {
        notes.note_on(Note::Withdrawn, host_sys::files::save_mount());
    }
}

fn slot_note(kind: i32, rel: &str) -> Option<Note> {
    match kind {
        READ => slot_of(rel, true).map(Note::Read),
        UNKNOWN_LOAD => slot_of(rel, true).map(|_| Note::UnknownLoad),
        CREATED => slot_of(rel, false).map(Note::Created),
        DELETED => slot_of(rel, false).map(Note::Deleted),
        _ => None,
    }
}

/// Record a writable mount in the same order as the writes that cross a change of account.
///
/// # Safety
///
/// `uid` is null or a NUL-terminated account identifier valid until this call returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_save_mount(mount: u64, uid: *const core::ffi::c_char) {
    game_core::save_now::mount_changed();
    if let Some(notes) = notes() {
        // SAFETY: The host keeps uid valid through this call.
        notes.mounted(mount, unsafe { account_id(uid) });
    }
}

unsafe fn account_id(uid: *const core::ffi::c_char) -> Option<u128> {
    if uid.is_null() {
        return None;
    }
    // SAFETY: Both host callbacks supply a NUL-terminated identifier for this call.
    let bytes = unsafe { core::ffi::CStr::from_ptr(uid) }.to_bytes();
    std::str::from_utf8(bytes)
        .ok()
        .filter(|s| s.len() == 32 && s.bytes().all(|b| b.is_ascii_hexdigit()))
        .and_then(|s| u128::from_str_radix(s, 16).ok())
}

/// Remove mod data for a deleted slot on an inactive account.
///
/// # Safety
///
/// `uid` is null or a NUL-terminated account identifier valid until this call returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_save_slot_deleted(uid: *const core::ffi::c_char, slot: core::ffi::c_int, mount: u64) {
    // SAFETY: The host keeps uid valid through this call.
    if let Some(uid) = unsafe { account_id(uid) }
        && let Some(notes) = notes()
    {
        notes.note_on(Note::AccountDeleted(uid, slot), mount);
    }
}

/// Record the opening name and the active generation that can supply its snapshot, or zero if unrelated.
#[unsafe(no_mangle)]
pub extern "C" fn game_save_write_started(
    write: u64,
    slot: core::ffi::c_int,
    mount: u64,
    at_ns: i64,
    active_mount: u64,
) {
    if let Some(notes) = notes() {
        notes.write_started(write, slot, mount, at_ns, active_mount);
    }
    trace_write("started", write, slot);
}

/// Queue a load or directory change on its original mount. Writes take the identified path below.
///
/// # Safety
///
/// `rel` must point to a NUL-terminated path for the duration of this call, or be null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_save_note(kind: core::ffi::c_int, rel: *const core::ffi::c_char, mount: u64) {
    if rel.is_null() || mount == 0 {
        return;
    }
    // SAFETY: The caller supplies a NUL-terminated path and the null case returned above.
    let rel = unsafe { core::ffi::CStr::from_ptr(rel) }.to_string_lossy();
    let Some(note) = slot_note(kind, &rel) else { return };
    // (a save read: the Cheats page's actions still waiting were asked of the save before)
    if matches!(note, Note::Read(_) | Note::UnknownLoad) {
        game_core::debug::save_read();
    }
    if let Some(notes) = notes() {
        notes.note_on(note, mount);
    }
}

/// Queue an identified write. The host clock records the phase even if the next frame is late.
#[unsafe(no_mangle)]
pub extern "C" fn game_save_write_note(
    kind: core::ffi::c_int,
    write: u64,
    slot: core::ffi::c_int,
    mount: u64,
    at_ns: i64,
) {
    let (kind, phase) = match kind {
        GAME_SAVE_WRITE_STARTED => (SaveWriteKind::Started, "started"),
        GAME_SAVE_WRITE_STAGED => (SaveWriteKind::Staged, "staged"),
        GAME_SAVE_WRITE_PUBLISHED => (SaveWriteKind::Published, "published"),
        GAME_SAVE_WRITE_DISCARDED => (SaveWriteKind::Discarded, "discarded"),
        _ => return,
    };
    if let Some(notes) = notes() {
        notes.host_write(kind, write, slot, mount, at_ns);
    }
    trace_write(phase, write, slot);
}

fn trace_write(phase: &str, write: u64, slot: i32) {
    if game_core::session::trace_saves() {
        host_sys::log::info(&format!("save write: phase={phase} write={write} slot={slot}"));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn host_write_phases_reach_storage_without_a_request_or_frame() {
        use std::sync::Arc;

        use SaveWriteKind::{Discarded, Published, Staged, Started};
        use api::disk::MemDisk;
        use api::storage::{SaveWriteCursor, Storage, StorageConfig};

        let storage = Storage::new(StorageConfig {
            disk: Arc::new(MemDisk::new()),
            root: "/u/modstore".into(),
            save_root: None,
            save_profile: None,
            mods_list: None,
            save_user: Box::new(|| Some("0001".into())),
        });
        let notes = storage.notes();
        let previous = NOTES.lock().unwrap().replace(notes.clone());
        let older = u64::from(u32::MAX) + 1;
        let newer = older + 1;
        game_save_write_started(older, 98, 42, 73, 0);
        game_save_write_note(GAME_SAVE_WRITE_DISCARDED, older, 98, 42, 73);
        game_save_write_started(newer, 98, 42, 73, 43);
        game_save_write_note(GAME_SAVE_WRITE_STAGED, newer, 98, 42, 73);
        game_save_write_note(GAME_SAVE_WRITE_PUBLISHED, newer, 98, 42, 73);
        storage.flush_handle().flush(1_000_000_000, None);
        *NOTES.lock().unwrap() = previous;

        let mut cursor = SaveWriteCursor::default();
        let got = notes.save_write_events(&mut cursor);
        assert!(!notes.watching());
        assert_eq!(got.missed, 0);
        assert!(got.events.iter().all(|event| event.mount == 42 && event.at_ns == 73));
        assert_eq!(
            got.events.iter().map(|e| (e.kind, e.write, e.slot)).collect::<Vec<_>>(),
            [
                (Started, older, 98),
                (Discarded, older, 98),
                (Started, newer, 98),
                (Staged, newer, 98),
                (Published, newer, 98)
            ]
        );
        assert!(notes.save_write_events(&mut cursor).events.is_empty());
    }

    /// Every load reads the save's progress file, one from the pause menu too (which `save.load` does not see).
    #[test]
    fn a_save_read_drops_the_cheats_actions_still_waiting() {
        use game_core::debug::{clear_queued_actions, queue_action, queued_actions};
        let note = |kind, rel: &std::ffi::CStr| {
            clear_queued_actions();
            queue_action(118);
            // SAFETY: rel is a NUL-terminated string that outlives the call.
            unsafe { game_save_note(kind, rel.as_ptr(), 1) };
            queued_actions()
        };
        assert_eq!(note(READ, c"slot_02/progress.sav"), 0, "a load");
        assert_eq!(note(UNKNOWN_LOAD, c"slot_02/progress.sav"), 0, "a load whose slot is not known");
        assert_eq!(note(READ, c"slot_02/caption.sav"), 1, "the list of saves reads its pictures: no load");
        assert_eq!(note(CREATED, c"slot_02"), 1, "a new slot is a save written");
        clear_queued_actions();
    }

    #[test]
    fn file_notes_only_cover_loads_and_directory_changes() {
        assert_eq!(slot_note(READ, "/slot_07/progress.sav"), Some(Note::Read(7)));
        assert_eq!(slot_note(READ, "slot_07/caption.sav"), None);
        assert_eq!(slot_note(CREATED, "slot_08"), Some(Note::Created(8)));
        assert_eq!(slot_note(DELETED, "slot_08"), Some(Note::Deleted(8)));
        assert_eq!(slot_note(CREATED, "account.sav"), None);
        assert_eq!(slot_note(2, "slot_08/progress.sav"), None);
        assert_eq!(slot_note(UNKNOWN_LOAD, "slot_07/progress.sav"), Some(Note::UnknownLoad));
        assert_eq!(slot_note(UNKNOWN_LOAD, ""), None);
    }
}
