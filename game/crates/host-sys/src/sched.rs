/// An event of the scheduling trace (`HOS_CHAIN`, host/hos.h's `HOS_CHAIN_*`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Chain {
    /// A wait that blocks begins.
    Wait = 1,
    /// It ends.
    Woke = 2,
    /// A signal that can end one.
    Signal = 3,
}

/// The calling guest thread gives its virtual core up for a block, so another thread runs meanwhile: `true` when it
/// held one, and then takes it back with [`vcore_back`] after the block.
#[must_use]
pub fn vcore_away() -> bool {
    // SAFETY: a call on the calling thread's own state.
    unsafe { crate::host::hos_vcore_away() != 0 }
}

/// The calling guest thread takes a virtual core back after [`vcore_away`] said it gave one up (this may wait).
pub fn vcore_back() {
    // SAFETY: a call on the calling thread's own state.
    unsafe {
        crate::host::hos_vcore_back();
    }
}

/// An event of the scheduling trace, by its key (the word or block waited on); nothing unless `HOS_CHAIN` records.
pub fn chain(kind: Chain, key: u64) {
    // SAFETY: the host's int flag, read atomically.
    if unsafe { crate::host::hos_chain_on.load(core::sync::atomic::Ordering::Relaxed) } != 0 {
        // SAFETY: a value call.
        unsafe { crate::host::hos_chain_note(kind as i32, key, 0) };
    }
}

/// A sleep of the calling guest thread the host did not make (the game side's own wait), for the FPS counter's
/// Breakdown of where the frame's time went.
pub fn note_slept(ns: i64) {
    // SAFETY: a value call on the calling thread's counter.
    unsafe {
        crate::host::hos_note_slept(ns);
    }
}
