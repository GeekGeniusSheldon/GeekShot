//! `longshot/actors`' materials: an actor's model's materials read (`materials`) and hidden (`setMaterialVisible`),
//! over `game_core::materials`. Each hidden material is a live effect in the journal: a mod that stops takes its
//! hidden materials with it. Several mods may hide the same material of an actor: it is shown again when none hides
//! it. An actor the list removes ends every hide of it: each is given back at the actor's next update, should it still
//! be there. What the mods ask is published once a frame, after the last of the mods' code
//! ([`Services::materials_frame_step`]).

use game_sites::MainThread;

use crate::bindings::{GameMode, MaterialState};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::journal::LiveKey;
use crate::value::Handle;

use super::Services;

/// A mod's materials hidden at once.
pub const HIDDEN_PER_MOD: usize = 64;

/// One mod's hide of one material of one actor.
pub(crate) struct Hiding {
    owner: ModId,
    actor: Handle,
    address: u64,
    material: String,
    live: LiveKey,
}

impl Services {
    pub(crate) fn materials_read(&self, cx: &mut CallCx<'_>, actor: Handle) -> ApiResult<Option<Vec<MaterialState>>> {
        let main = cx.main()?;
        let Some(a) = Self::pose_actor(main, actor) else { return Ok(None) };
        Ok(game_core::materials::materials(main, a.address)
            .map(|all| all.into_iter().map(|m| MaterialState { name: m.name, visible: m.shown }).collect()))
    }

    pub(crate) fn material_set_visible(
        &self,
        cx: &mut CallCx<'_>,
        actor: Handle,
        material: &str,
        visible: bool,
    ) -> ApiResult<bool> {
        if !game_core::materials::name_ok(material) {
            return Err(ApiError::argument(format!(
                "a material's name is 1 to {} bytes of printable ASCII, no space",
                game_core::materials::NAME_MAX - 1
            )));
        }
        let main = cx.main()?;
        let id = cx.mod_id.clone();
        if visible {
            return Ok(match self.hiding_drop(main, &id, actor, material) {
                Some(k) => {
                    self.live_end(k);
                    true
                }
                None => false,
            });
        }
        {
            let s = self.actors.borrow();
            if s.hidings.iter().any(|h| h.owner == id && h.actor == actor && h.material == material) {
                return Ok(true);
            }
            if s.hidings.iter().filter(|h| h.owner == id).count() >= HIDDEN_PER_MOD {
                return Err(ApiError::limit(format!(
                    "a mod hides at most {HIDDEN_PER_MOD} materials at once (show one again first)"
                )));
            }
        }
        let Some(a) = Self::pose_actor(main, actor) else { return Ok(false) };
        if self.game_mode() != GameMode::Play || !game_core::materials::set_visible(main, a.address, material, false) {
            return Ok(false);
        }
        let what = format!("{} of {} hidden", material, if a.type_name.is_empty() { "an actor" } else { &a.type_name });
        let (owner, name) = (id.clone(), material.to_owned());
        let live = self.live_add(main, &id, what, move |s, main| {
            s.hiding_drop(main, &owner, actor, &name);
        });
        self.actors.borrow_mut().hidings.push(Hiding {
            owner: id,
            actor,
            address: a.address,
            material: material.to_owned(),
            live,
        });
        Ok(true)
    }

    /// The frame's hides and releases published for the actors' next updates: after the frame's last script callbacks
    /// (the together step, the flushes) and the journal's undos (a stop's releases), so all of them reach the next update.
    pub(crate) fn materials_frame_step(&self, main: &MainThread) {
        game_core::materials::frame(main);
    }

    /// This mod's hide of the actor's material ended (shown again when no other mod hides it).
    fn hiding_drop(&self, main: &MainThread, id: &ModId, actor: Handle, material: &str) -> Option<LiveKey> {
        let mut s = self.actors.borrow_mut();
        let i = s.hidings.iter().position(|h| &h.owner == id && h.actor == actor && h.material == material)?;
        let h = s.hidings.remove(i);
        if !s.hidings.iter().any(|o| o.actor == actor && o.material == material) {
            game_core::materials::set_visible(main, h.address, material, true);
        }
        Some(h.live)
    }

    /// The list removed the actor: every hide of it ends, given back should it update again.
    pub(crate) fn materials_actor_gone(&self, main: &MainThread, actor: Handle) {
        let gone: Vec<(LiveKey, u64)> = {
            let mut s = self.actors.borrow_mut();
            let mut gone = Vec::new();
            s.hidings.retain(|h| {
                let keep = h.actor != actor;
                if !keep {
                    gone.push((h.live, h.address));
                }
                keep
            });
            gone
        };
        for (k, address) in gone {
            game_core::materials::let_go(main, address);
            self.live_end(k);
        }
    }
}
