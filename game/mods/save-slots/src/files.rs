//! Which file each slot is: the slot numbers past the game's 6 kept apart from Master Quest's.
//!
//! The game keeps 6 slots a quest and names their folders `slot_NN` by the slot, Master Quest's 6 higher (`slot_06` to
//! `slot_11`): three of its functions add the 6 as they store a request's file slot (`f_811f4910`, `f_80cdc350`,
//! `f_832e1db0`; `nn_fs`'s paths cannot tell normal 6 from Master Quest 0). Past 6 the two quests take turns:
//! normal `slot_12, 14, 16 ...`, Master Quest `slot_13, 15, 17 ...`, so each quest has 50 slots up to `slot_99` and
//! neither writes the other's. The three sites (`save.fileSlot`, `save.fileSlotOther`, `save.fileSlotThird`) replace
//! the first store of the file slot with the mapped one; the game's own numbering below 6 is unchanged.

use game_core::mem;
use game_sites::SiteCx;

use crate::config;
use crate::layout::GAME_SLOTS;

/// The folder number of a quest's slot (`logical`, 0 up): below 6 the game's (`slot_00`..`slot_05`, Master Quest
/// `slot_06`..`slot_11`), past them normal `12 + 2(i - 6)`, Master Quest `13 + 2(i - 6)`.
#[must_use]
pub fn file_slot(master_quest: bool, logical: u32) -> u32 {
    let game = GAME_SLOTS as u32;
    if logical < game {
        logical + if master_quest { game } else { 0 }
    } else {
        2 * game + 2 * (logical - game) + u32::from(master_quest)
    }
}

/// `save.fileSlot` (replace `str w19, [x9, #0xc]` in `f_811f4910`; w19 the slot, already 6 higher in Master Quest
/// (w10 bit 0): the game's `csel`): the mapped folder number stored, and kept in w19.
pub fn on_file_slot(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let (request, slot, master_quest) = (g.x(9), g.w(19), g.w(10) & 1 != 0);
    let mut file = slot;
    if config::slots_at_boot() && (slot as i32) >= 0 {
        let logical = if master_quest { slot.wrapping_sub(GAME_SLOTS as u32) } else { slot };
        if (logical as i32) >= 0 {
            file = file_slot(master_quest, logical);
        }
    }
    let _ = mem::write::<u32>(request, 0xc, file);
    g.set_w(19, file);
    0
}

/// `save.fileSlotOther` and `save.fileSlotThird` (replace `str w8, [x10, #0x10]`, the first store of the slot, in
/// `f_80cdc350` and `f_832e1db0`; w8 the slot, the Master Quest flag in `flag` (w9, w11), which then adds 6 and stores
/// again): the mapped folder number stored, and the flag cleared so the game's own add is not made over it.
fn store_mapped(cx: &mut SiteCx<'_, '_>, flag: usize) -> i32 {
    let g = cx.guest();
    let (request, slot) = (g.x(10), g.w(8));
    if !config::slots_at_boot() {
        let _ = mem::write::<u32>(request, 0x10, slot);
        return 0;
    }
    let file = file_slot(g.w(flag) != 0, slot);
    let _ = mem::write::<u32>(request, 0x10, file);
    g.set_w(8, file);
    g.set_w(flag, 0);
    0
}

/// `save.fileSlotOther` (`f_80cdc350`, the flag in w9).
pub fn on_file_slot_other(cx: &mut SiteCx<'_, '_>) -> i32 {
    store_mapped(cx, 9)
}

/// `save.fileSlotThird` (`f_832e1db0`, the flag in w11).
pub fn on_file_slot_third(cx: &mut SiteCx<'_, '_>) -> i32 {
    store_mapped(cx, 11)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_game_s_six_are_as_they_were() {
        for i in 0..6 {
            assert_eq!(file_slot(false, i), i);
            assert_eq!(file_slot(true, i), 6 + i);
        }
    }

    #[test]
    fn past_six_the_quests_take_turns_to_slot_99() {
        assert_eq!((file_slot(false, 6), file_slot(true, 6)), (12, 13));
        assert_eq!((file_slot(false, 7), file_slot(true, 7)), (14, 15));
        assert_eq!((file_slot(false, 49), file_slot(true, 49)), (98, 99));
        let mut seen = std::collections::BTreeSet::new();
        for mq in [false, true] {
            for i in 0..50 {
                assert!(seen.insert(file_slot(mq, i)), "each folder once");
            }
        }
        assert_eq!(seen.len(), 100);
        assert_eq!(seen.last(), Some(&99));
    }
}
