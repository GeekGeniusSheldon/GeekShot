//! Link's lock-on kept from him (`player.blockLockOn`): the mods' blocks, each a handle, and the frame's step that has
//! the core hold his lock-on invalid while any stands (`game_core::player::hold_lock_on_block`, published by the main
//! thread after the update listeners, made by his own update). The blocks stand together: lock-on is the game's again
//! once the last is released.

use game_sites::MainThread;

use crate::bindings::{HandleType, LockOnBlockApi, Permission};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::journal::LiveKey;
use crate::value::Handle;

use super::Services;
use super::slots::Slots;

/// The blocks a mod may hold at once.
pub(crate) const BLOCKS_PER_MOD: usize = 16;
/// The blocks held at once, every mod's together.
const BLOCKS: usize = 256;

/// The mods' blocks.
pub(crate) struct LockOn {
    blocks: Slots<LiveKey>,
}

impl Default for LockOn {
    fn default() -> Self {
        Self { blocks: Slots::new(HandleType::LockOnBlock, BLOCKS) }
    }
}

impl Services {
    /// `player.blockLockOn`: a block of this mod's, standing until it is released or the mod stops.
    pub(crate) fn player_block_lock_on(&self, cx: &CallCx<'_>) -> ApiResult<Handle> {
        let main = cx.main()?;
        let id = cx.mod_id.clone();
        let (h, first) = {
            let mut s = self.actors.borrow_mut();
            let l = &mut s.lock_on;
            let held = l.blocks.count_of(&id);
            if held >= BLOCKS_PER_MOD {
                return Err(ApiError::limit(format!(
                    "a mod holds at most {BLOCKS_PER_MOD} lock-on blocks at once: release one first"
                )));
            }
            let first = held == 0;
            let h = l.blocks.insert(&id, LiveKey::default()).ok_or_else(|| {
                ApiError::limit(format!("{BLOCKS} lock-on blocks stand already (every mod's): release one first"))
            })?;
            (h, first)
        };
        let owner = id.clone();
        let live = self.live_add(main, &id, "a block of Link's lock-on (player.blockLockOn)".into(), move |s, _| {
            s.lock_on_drop(&owner, h);
        });
        if let Some(k) = self.actors.borrow_mut().lock_on.blocks.get_mut(&id, h) {
            *k = live;
        }
        if first {
            host_sys::log::info(&format!("mods: {id}: blocks Link's lock-on"));
        }
        Ok(h)
    }

    /// This mod's block `h` taken out: its live effect's key, if it was one of the mod's.
    fn lock_on_drop(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        let mut s = self.actors.borrow_mut();
        let key = s.lock_on.blocks.remove(id, h)?;
        if s.lock_on.blocks.count_of(id) == 0 {
            host_sys::log::info(&format!("mods: {id}: lets go of Link's lock-on"));
        }
        Some(key)
    }

    /// Whether a block stands now: one that holds `state.write`, of a running mod or of its tests (`tests:<id>`, which
    /// block as their mod while it runs; their blocks go when they end, as a mod's go when it stops).
    fn lock_on_blocked(&self) -> bool {
        self.actors.borrow().lock_on.blocks.iter().any(|(_, owner, _)| {
            self.runs_id(owner.as_str().strip_prefix("tests:").unwrap_or(owner.as_str()))
                && self.holds_p(owner, Permission::StateWrite)
        })
    }

    /// The frame's step, after every update listener and the journal's undos: whether a block stands published for
    /// Link's update, which holds his lock-on invalid from his next one and gives it back once the last ends.
    pub(crate) fn lock_on_step(&mut self, main: &MainThread) {
        game_core::player::hold_lock_on_block(main, self.lock_on_blocked());
    }
}

impl LockOnBlockApi for Services {
    fn release(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        if let Some(k) = self.lock_on_drop(cx.mod_id, this) {
            self.live_end(k);
        }
        Ok(())
    }
}
