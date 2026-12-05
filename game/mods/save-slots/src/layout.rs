//! The build e0f3ccfa (version 1.1.1) fields, hashes and numbers this mod reads and writes, its own. The game's
//! functions and globals it names are the core's named locations (`saves.*` in `game/sites/sites.toml`,
//! `game_core::locations::Location::saves_*`); the sites are in `sites.toml`. What each is for: the README.

// ---- the slots

/// The game's own number of slots (Master Quest's are the same 6 again, `slot_06` to `slot_11`).
pub const GAME_SLOTS: i32 = 6;
/// The most slots a quest has: 50, the two quests taking turns past the game's 6 up to `slot_99` ([`crate::files`]).
pub const MAX_SLOTS: i32 = 50;

// ---- the caption manager (0xb8 bytes): what Continue, Load and the save list show of each slot

/// Its size, as the game allocates it.
pub const MGR_SIZE: u64 = 0xb8;
/// The normal array, `{num i32, max i32, ptrs u64}`.
pub const MGR_NORMAL: u64 = 8;
/// Master Quest's array.
pub const MGR_MQ: u64 = 72;
/// Its state byte: 4 once ready.
pub const MGR_STATE: u64 = 140;
/// The state of a ready manager.
pub const MGR_READY: u8 = 4;
/// "A save exists" (normal).
pub const MGR_HAS_SAVE: u64 = 142;
/// "A save exists" (Master Quest).
pub const MGR_HAS_SAVE_MQ: u64 = 143;
/// 1 in Master Quest mode: which array is active.
pub const MGR_MQ_MODE: u64 = 145;
/// An array longer than this is not a manager's: left to the game.
pub const MAX_RECORDS: u32 = 4096;

// ---- a caption record (one slot's)

/// Its state byte: 5 once read.
pub const REC_STATE: u64 = 0;
/// A ready record's state.
pub const REC_READY: u8 = 5;
/// Its slot number.
pub const REC_SLOT: u64 = 4;
/// The save's local date: year, month, day, hour, minute, second (u32 each, from +448).
pub const REC_DATE: u64 = 448;
/// 1: an autosave.
pub const REC_AUTOSAVE: u64 = 472;
/// The place string's pointer (its capacity, i32, at +568).
pub const REC_PLACE: u64 = 560;
/// The place string's capacity.
pub const REC_PLACE_CAP: u64 = 568;
/// Bit 0: the record holds a save.
pub const REC_USABLE: u64 = 640;
/// 1 puts the record's place under the place tests.
pub const REC_FLAG_1435: u64 = 1435;
/// Bytes of a record the list reads.
pub const REC_LIST_READ: u64 = 648;
/// A place string's bytes kept, its NUL included.
pub const PLACE_MAX: usize = 256;

// ---- the autosave's request (Save_ChooseSlot's x0)

/// The slot chosen (u32; -1 none).
pub const REQ_SLOT: u64 = 0;
/// Its state byte: 3 once chosen.
pub const REQ_STATE: u64 = 4;
/// The chosen state.
pub const REQ_CHOSEN: u8 = 3;
/// Bit 4: the same-place rule.
pub const REQ_FLAGS: u64 = 5;
/// Seconds within the same hour that a save counts as the same one.
pub const REQ_WINDOW: u64 = 12;

// ---- the manual save's query node (SeqQueryGameDataGetManualSaveIndex)

/// Its output: a tagged pointer (bit 1: tell the graph of a change) to the u32.
pub const QUERY_OUT: u64 = 32;
/// The TLS slot's index in the notice owner (`saves.noticeOwner`).
pub const NOTICE_TLS: u64 = 84;
/// The value a changed output's notice sets.
pub const NOTICE_SET: u64 = 0x8000_0001;

// ---- the scratch frame below a hooked function's stack (the game's functions run below it)

/// How far below the site's sp the frame starts.
pub const FRAME_BELOW: u64 = 0x100;
/// The place string's `{ptr, cap}`, its 128 bytes at +12.
pub const FRAME_PLACE: u64 = 0;
/// The place string's bytes.
pub const FRAME_PLACE_DATA: u64 = 12;
/// The place string's buffer size.
pub const FRAME_PLACE_CAP: u32 = 0x80;
/// The clock's seconds.
pub const FRAME_SECS: u64 = 0x90;
/// The calendar's fields: year, month, day, weekday, hour, minute, second (u32 each).
pub const FRAME_CAL: u64 = 0xa0;

// ---- the save list (UISystemLoadListScreen, layout SystemLoadList_00) and Save.module's nodes

/// murmur3("SystemSaveLoad_00"): the confirm screen.
pub const H_CONFIRM: u32 = 0x3428_76f1;
/// murmur3("SystemLoadList_00"): the save and load list.
pub const H_LIST: u32 = 0x7303_3aab;
/// A node's graph instance (`[+16]` the file, `[[+16]+16]` its bytes).
pub const NODE_INST: u64 = 8;
/// A node's flags (bits 30-31: 2 done).
pub const NODE_FLAGS: u64 = 24;
/// The screen's hash, where the screen nodes keep it.
pub const NODE_HASH: u64 = 32;
/// SeqExecuteWaitScreenAnimEnd's ScreenName input (`[[+56] & ~3]`: its text).
pub const NODE_ANIM_SCREEN: u64 = 56;
/// A wait node's request (the node's +32).
pub const WAIT_REQ: u64 = 32;
/// A request's owner: the screen's input list (the screen's +184).
pub const REQ_OWNER: u64 = 16;
/// A request's decided button name `{text, length i32, capacity i32}`.
pub const REQ_NAME: u64 = 40;
/// A request's decided part.
pub const REQ_PART: u64 = 184;
/// A screen's input list.
pub const SCREEN_INPUT: u64 = 184;
/// The list screen's slide list wrapper: +96 its cards' count, +104 the cards.
pub const SCREEN_LIST: u64 = 688;
/// The wrapper's card count.
pub const LIST_CARDS_N: u64 = 96;
/// The wrapper's card pointers.
pub const LIST_CARDS: u64 = 104;
/// A save card's layout (what the game re-arms its captures by).
pub const CARD_LAYOUT: u64 = 32;
/// A save card's part pane.
pub const CARD_PART: u64 = 48;
/// The entry a save card shows.
pub const CARD_ENTRY: u64 = 600;
/// An `.ainb` file's magic, "AIB ".
pub const AINB_MAGIC: u32 = 0x2042_4941;
/// Its string pool's offset.
pub const AINB_POOL: u64 = 0x24;
/// Its file name's offset into the pool.
pub const AINB_NAME: u64 = 8;
/// Save.module's file name.
pub const SAVE_MODULE: &str = "Save.module";
/// The confirm's Yes.
pub const YES: &str = "Pa_CheckButton_00";
/// The confirm's No.
pub const NO: &str = "Pa_CheckButton_01";
/// The confirm's animation screen.
pub const CONFIRM_NAME: &str = "SystemSaveLoad_00";

// ---- the app menu overlay (UISystemOverlayScreen, layout SystemOverlay_00)

/// Its layout.
pub const OVERLAY_LAYOUT: u64 = 40;
/// Its kind (Preset).
pub const OVERLAY_KIND: u64 = 712;
/// The Save's kind.
pub const KIND_SAVE: u32 = 12;
/// The guide keys: None, A, B, X, Y ...
pub const KEY_A: u64 = 1;
/// B.
pub const KEY_B: u64 = 2;
/// X.
pub const KEY_X: u64 = 3;
/// A guide's label "Back".
pub const LABEL_BACK: u64 = 0;
/// A guide's label "Reset" (the text is set over it).
pub const LABEL_RESET: u64 = 1;
/// The guides' text panes: the first's (Select) and the third's (Save as New).
pub const GUIDE_TEXT_PATH: &str = "Pa_Guide_00/T_Guide_00";
/// ... the third's.
pub const GUIDE3_TEXT_PATH: &str = "Pa_Guide_02/T_Guide_00";
/// The pause overlay's message for A's guide ("Select", in the player's language).
pub const SELECT_MESSAGE: &str = "Guide_Select";
/// Its English, when the message is not found.
pub const SELECT_TEXT: &str = "Select";
/// The guide panes the overlay shows and hides (`saves.overlayShow`, `f_83424a20`: the first n shown, the rest hidden):
/// their count (u32, 2 in SystemOverlay_00: the copy is not among them) ...
pub const OVERLAY_GUIDES_N: u64 = 696;
/// ... and their array (a pane's pointer each).
pub const OVERLAY_GUIDES: u64 = 704;
/// A pane's flags: bit 0 shown (`f_8022aea0`, the show's own).
pub const PANE_FLAGS: u64 = 0xa8;
/// The third guide's pane, the copy.
pub const GUIDE3_PANE: &str = "Pa_Guide_02";
/// The overlay's title's text pane (`f_83424980` fills it from the kind's message as the overlay opens).
pub const TITLE_PATH: &str = "T_Title_00";

// ---- the screens, as the Sequence's screen nodes reach them (crate::switch)

/// The screen manager's index of screens by their names' hashes.
pub const MGR_INDEX: u64 = 0x48;
/// The index's find (vtable byte offset): (index, hash) to a screen's number.
pub const INDEX_FIND: u64 = 0x50;
/// The manager's screen count (u32).
pub const MGR_COUNT: u64 = 0x8;
/// The manager's screens (a pointer each).
pub const MGR_SCREENS: u64 = 0x10;
/// A screen's open (vtable byte offset): (screen, 1), as SeqExecuteOpenScreen's enter calls it.
pub const SCREEN_OPEN: u64 = 0x28;
/// A screen's close (vtable byte offset): (screen, -1), as SeqExecuteCloseAndUnloadScreen's update calls it.
pub const SCREEN_CLOSE: u64 = 0x30;
/// A screen's flags (u16).
pub const SCREEN_HELD: u64 = 0x1ae;
/// The flag that keeps a closed screen loaded a while longer (the close node waits while it is set).
pub const SCREEN_HELD_BIT: u16 = 0x200;
/// The UI module's screen loader.
pub const UI_LOADER: u64 = 0xf0;
/// The confirm's mode (u32: 0 save, 1 load), as SetSaveLoadScreen sets it.
pub const CONFIRM_MODE: u64 = 0x2ac;
/// Whether the confirm is the title's (u8), as SetSaveLoadScreen sets it.
pub const CONFIRM_IS_TITLE: u64 = 0x2b0;

// ---- the list's background (SystemLoadList_00's P_ListBg_00), its pane table

/// A screen's layout's pane table (as Layout_FindPane, `f_8078e2b0`, reaches it).
pub const LAYOUT_TABLE: u64 = 0x80;
/// The table's layout file (its `+0x18` name, `[+0x20]` the panes' names).
pub const TABLE_RES: u64 = 0xf8;
/// The table's panes, 0xb0 bytes each.
pub const TABLE_PANES: u64 = 0x100;
/// The table's pane count (u16).
pub const TABLE_COUNT: u64 = 0x13c;
/// The layout file's name.
pub const RES_NAME: u64 = 0x18;
/// The layout file's panes' names (a pointer each).
pub const RES_PANE_NAMES: u64 = 0x20;
/// A pane's size.
pub const PANE_SIZE: u64 = 0xb0;
/// A pane's table.
pub const PANE_TABLE: u64 = 0x18;
/// A pane's own y (f32).
pub const PANE_OWN_Y: u64 = 0x70;
/// A pane's dirty bit for its transform (`+0`, bit 6).
pub const DIRTY_TRANSFORM: u32 = 0x40;
/// The list's layout.
pub const LIST_LAYOUT: &str = "SystemLoadList_00";
/// Its background panel.
pub const LIST_PANEL: &str = "P_ListBg_00";

// ---- the pad (HidNpadButton bits, as the game was given them)

/// A.
pub const PAD_A: u32 = 0;
/// B.
pub const PAD_B: u32 = 1;
/// X.
pub const PAD_X: u32 = 2;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_hashes_are_their_names() {
        assert_eq!(game_core::flags::hash(b"SystemSaveLoad_00"), H_CONFIRM);
        assert_eq!(game_core::flags::hash(b"SystemLoadList_00"), H_LIST);
    }
}
