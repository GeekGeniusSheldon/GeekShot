//! What the save trace and the "is this Link" check read: build e0f3ccfa's code addresses, and offsets both builds
//! share. The player record's class is not here: it is the named location `rules.lifeVtable`, which carries an entry
//! per build, because the two builds put that class in different places.

use crate::mem::Field;

// ---- the save manager's request (save.request) ----

/// The return address (LR) of the save manager's queueing call the Transition autosave comes through, named in the table
/// as `saves.queueCaller`. A build that names none reads as 0, and nothing matches it: see `is_transition_autosave`.
#[must_use]
pub fn save_queue_caller() -> u64 {
    crate::locations::Location::saves_queueCaller.addr()
}

/// From the stack pointer at the site: where that caller keeps the address it was asked from.
pub const SAVE_PARENT: Field<u64> = Field::new(24);

/// The Transition autosave's request sites, each with its reason (x1): the three `saves.transitionSite*` rows. A crossing
/// can queue both arrival requests as well as the transition's. A site a build does not name reads as 0 and is left out of
/// `transition_sites` rather than kept as a place no build has.
pub const TRANSITION_REASONS: [(crate::locations::Location, u32); 3] = [
    (crate::locations::Location::saves_transitionSiteReason6, 6),
    (crate::locations::Location::saves_transitionSiteReason2, 2),
    (crate::locations::Location::saves_transitionSiteReason1, 1),
];

/// Those places for this build, each with its reason: the ones its table names.
#[must_use]
pub fn transition_sites() -> [(u64, u32); 3] {
    let mut out = [(0, 0); 3];
    for (i, (loc, reason)) in TRANSITION_REASONS.into_iter().enumerate() {
        out[i] = (loc.addr(), reason);
    }
    out
}

// ---- Link ----

/// The record's resource record.
pub const PLAYER_RESOURCE: Field<u64> = Field::new(16);
/// The resource's name, its first four bytes: "Play".
pub const RESOURCE_NAME_HEAD: Field<u32> = Field::new(88);
/// "Play" as a little-endian word.
pub const RESOURCE_NAME_HEAD_IS: u32 = 0x7961_6c50;
/// The name's next two bytes: "er".
pub const RESOURCE_NAME_TAIL: Field<u16> = Field::new(92);
/// "er" as a little-endian half-word.
pub const RESOURCE_NAME_TAIL_IS: u16 = 0x7265;
/// The name's end: its NUL ("Player" and nothing more).
pub const RESOURCE_NAME_END: Field<u8> = Field::new(94);

/// `Sequence_IsLoadingBanc`. (also layout::travel)
pub const SEQ_IS_LOADING_BANC: u32 = 0xef2b_60c2;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_resource_name_spells_player() {
        let mut b = RESOURCE_NAME_HEAD_IS.to_le_bytes().to_vec();
        b.extend_from_slice(&RESOURCE_NAME_TAIL_IS.to_le_bytes());
        assert_eq!(b, b"Player");
        assert_eq!(RESOURCE_NAME_TAIL.offset(), RESOURCE_NAME_HEAD.offset() + 4);
        assert_eq!(RESOURCE_NAME_END.offset(), RESOURCE_NAME_TAIL.offset() + 2);
    }
}
