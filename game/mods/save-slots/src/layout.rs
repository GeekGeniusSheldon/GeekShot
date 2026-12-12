//! The build e0f3ccfa (version 1.1.1) fields, hashes and numbers this mod reads and writes, its own. The game's
//! functions and globals it names are the core's named locations (`saves.*` in `game/sites/sites.toml`,
//! `game_core::locations::Location::saves_*`); the sites are in `sites.toml`. What each is for: the README.

// ---- the slots

/// The game's own number of slots (Master Quest's are the same 6 again, `slot_06` to `slot_11`), as the API's
/// [`api::save_start::GAME_SLOTS`] has it: the title skip numbers the folders by it too.
pub const GAME_SLOTS: i32 = api::save_start::GAME_SLOTS as i32;
/// The most slots a quest has: 50, the two quests taking turns past the game's 6 up to `slot_99` ([`crate::files`]),
/// [`api::save_start::SLOTS_PER_QUEST`].
pub const MAX_SLOTS: i32 = api::save_start::SLOTS_PER_QUEST as i32;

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
/// Its "CaptionData" heap, where its picture and text go: 0 when the game had no room for one (#3509: the game makes
/// them out of one parent sized for its own 12 records, so with 50 a quest only the first 13 made have one). A save in
/// a record without one is drawn as a blank card that cannot be loaded.
pub const REC_CAPTION_HEAP: u64 = 0x20;
/// Its picture's storage, what its "CaptionData" heap is sized for (`[rec+0x78]`, 0xCC000).
pub const REC_PICTURE: u64 = 0x78;
/// The extra the game adds to the picture's storage for the heap it asks for (0x4100).
pub const CAPTION_EXTRA: u64 = 0x4100;
/// The header a heap's block takes beyond the size its create is given (a "CaptionData" is 852,224 + 0x20).
pub const HEAP_HEADER: u64 = 0x20;
/// The room a parent heap keeps after an extra caption heap (#3509): the game makes the records before the module
/// heaps and the render-target pool that come after them take their room, so the extras must leave that room and a
/// margin. It took about 581 MiB after the records at 7680 x 2160, the largest picture the game's output check takes
/// (`host/hos_wide_size.h`): 636.1 MiB free there before the extras, 55.2 MiB at play without them. The most extras the
/// mod asks for with no Master Quest save are normal's 37 and Master Quest's 13 free ones, 50 at about 0.81 MiB each
/// (40.6 MiB): with this reserve (596 MiB is the 581 and 15 more) 49 of them fit there. The order spends them: the
/// saves' records first, then Master Quest's 13 free ones, then normal's unused records past the game's 13, so the
/// last unused normal record is refused (normal 49 of its 50 records heaped), Master Quest keeps all 13, and play
/// keeps about 15 MiB (it kept about 21 MiB with the 40 extras before); each Master Quest save on disk past the
/// free ones asks for one more, and an unused record keeps the room of the records ahead of it (the saves made
/// after it, and for a normal one Master Quest's free ones: `slots::boot_reserve`); the slot cap covers the rest. A developer's `HOS_WIDE_MAX_PX` above 7680 x 2160's pixels makes a picture the output check does not take, untested: the extras then stop here.
pub const CAPTION_RESERVE: u64 = 596 << 20;
/// The room kept at a load site (#3509): the game loads its records and pictures once the first frame's module heaps
/// and render-target pool are made (measured: the picture step runs about 10 s in, at the room the boot leaves), so
/// that site only keeps a margin and the creation site's reserve guards the game's room. At 7680 x 2160 the boot leaves
/// about 15 MiB there with the extra heaps made, under this margin, so a save made in play into a record without a
/// heap loads as a blank card there (Save as New goes only into records with one); at smaller pictures there is room. The saves on disk at boot have theirs from the creation site.
pub const CAPTION_RESERVE_LOAD: u64 = 16 << 20;
/// The unused Master Quest records given a caption heap at boot for Save as New (#3509): its first 13 (slots 0 to 12),
/// as many as normal's records the game itself gives one, so a fresh Master Quest game can make 13 saves (7 manual
/// beside 6 autosaves) as Normal can (BeanBot L4, about 8.1 MiB more at boot than the game's three); its records
/// whose slot holds a save on disk get one at boot too, and the others as a save made in play loads, so only the slots
/// that hold a save take a heap.
pub const MQ_FREE: u32 = 13;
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
