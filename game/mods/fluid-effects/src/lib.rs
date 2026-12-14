//! Stops the game's native fluid manager at acquire and controls the low ground mist through graphics program hooks.

use api::error::ApiResult;
use api::journal::LiveKey;
use api::mods::{Mod, ModCx, ModError};
use api::services::{LogLevel, ModApi};
use api::value::Handle;
use game_core::{layout::fluid_effects as layout, locations::Location};

const FLUID_SIMULATION_OFF: &str = "fluid_simulation_off";
const GROUND_MIST_OFF: &str = "ground_mist_off";

// The programs for the visual mist draws, isolated with RX_VK_SKIP_FILE.
const GROUND_MIST_PROGRAMS: [u64; 12] = [
    0x00f5_ab41_9627_1dab,
    0x18a8_4e42_8aff_f4c9,
    0x195e_c728_a735_d906,
    0x3c70_7b63_8472_7e98,
    0x3d23_3ab7_e11f_ef84,
    0x723f_07e7_1cf9_95b0,
    0x9485_5c59_8add_b0aa,
    0x974e_a2c9_13cc_8443,
    0x9d98_2359_c66d_2b1f,
    0xa63e_5cf9_01bd_c56d,
    0xda7a_7ab2_8b8e_73d9,
    0xee93_08df_9930_dabb,
];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Manager {
    root: u64,
    effects: u64,
    flag: u64,
}

fn current_manager(mut read: impl FnMut(u64, &mut [u8]) -> ApiResult<()>) -> Option<Manager> {
    let root_slot = Location::fluidEffects_root.addr();
    let manager_vtable = Location::fluidEffects_managerVtable.addr();
    if root_slot == 0 || manager_vtable == 0 {
        return None;
    }
    let mut pointer = |address| {
        let mut bytes = [0; 8];
        read(address, &mut bytes).ok()?;
        let value = u64::from_le_bytes(bytes);
        (value != 0).then_some(value)
    };
    let root = pointer(root_slot)?;
    let effects = pointer(layout::EFFECTS.addr(root)?)?;
    let manager = pointer(layout::MANAGER.addr(effects)?)?;
    if pointer(layout::VTABLE.addr(manager)?)? != manager_vtable {
        return None;
    }
    Some(Manager { root, effects, flag: layout::ENABLED.addr(manager)? })
}

/// The fluid manager's switch and the mist draws' live hooks.
#[derive(Debug, Default)]
pub struct FluidEffects {
    simulation_off: bool,
    resume_requested: bool,
    stopped: Option<(Manager, LiveKey)>,
    mist_hidden: bool,
    mist_hooks: Vec<Handle>,
}

impl FluidEffects {
    fn read_simulation_setting(&mut self, cx: &mut ModCx<'_>) {
        self.simulation_off = cx.settings().get_bool(FLUID_SIMULATION_OFF).unwrap_or_default();
    }

    fn follow_mist_setting(&mut self, cx: &mut ModCx<'_>) {
        self.mist_hidden = cx.settings().get_bool(GROUND_MIST_OFF).unwrap_or_default();
        if self.mist_hidden {
            if let Err(e) = self.install_mist_hooks(&mut cx.api) {
                cx.api.log(LogLevel::Warn, &format!("waiting to hide ground mist: {e}"));
            }
        } else {
            let mut gfx = cx.api.gfx();
            for hook in self.mist_hooks.drain(..) {
                gfx.release_hook(hook);
            }
        }
    }

    fn install_mist_hooks(&mut self, api: &mut ModApi<'_>) -> ApiResult<()> {
        if self.mist_hooks.is_empty() {
            self.mist_hooks = api.gfx().skip_draws(&GROUND_MIST_PROGRAMS)?;
        }
        Ok(())
    }

    fn forget_stop(&mut self, api: &mut ModApi<'_>) {
        if let Some((_, key)) = self.stopped.take() {
            api.journal().done(key);
        }
    }

    fn update(&mut self, api: &mut ModApi<'_>) {
        if !self.simulation_off && !self.resume_requested {
            return;
        }
        let current = current_manager(|addr, out| api.memory_read_now(addr, out));
        if self.stopped.is_some_and(|(manager, _)| Some(manager) != current) {
            self.forget_stop(api);
        }
        let Some(manager) = current else { return };
        let mut flag = [0];
        if api.memory_read_now(manager.flag, &mut flag).is_err() {
            self.forget_stop(api);
            return;
        }
        let enabled = flag[0];
        if enabled != 0 {
            // The game ended our override. Even a failed attempt to reapply it must leave the old undo retired.
            self.forget_stop(api);
        }
        if self.simulation_off {
            // The manager may already be stopped. Clearing the switch still needs to resume it.
            self.resume_requested = true;
            if enabled == 0 {
                return;
            }
        } else if enabled != 0 {
            self.resume_requested = false;
            return;
        }
        let value = u8::from(!self.simulation_off);
        let Ok(key) = api.memory_override_byte(manager.flag, enabled, value, move |services| {
            current_manager(|addr, out| services.memory_read_now(addr, out)) == Some(manager)
        }) else {
            return;
        };
        if self.simulation_off {
            self.stopped = Some((manager, key));
        } else {
            // Resuming ends the override. No later undo should turn the manager back off.
            self.forget_stop(api);
            api.journal().done(key);
            self.resume_requested = false;
        }
    }
}

impl Mod for FluidEffects {
    fn start(&mut self, cx: &mut ModCx<'_>) -> Result<(), ModError> {
        self.read_simulation_setting(cx);
        self.follow_mist_setting(cx);
        Ok(())
    }

    fn frame(&mut self, cx: &mut ModCx<'_>) {
        self.update(&mut cx.api);
        if self.mist_hidden {
            // Retry while the setting is on. A full table can gain slots when other mods release hooks.
            let _ = self.install_mist_hooks(&mut cx.api);
        }
    }

    fn setting_changed(&mut self, cx: &mut ModCx<'_>, key: &str) {
        match key {
            FLUID_SIMULATION_OFF => self.read_simulation_setting(cx),
            GROUND_MIST_OFF => self.follow_mist_setting(cx),
            _ => {}
        }
    }

    fn stop(&mut self, _cx: &mut ModCx<'_>) {
        // The journal releases the hooks and revalidates the live manager before restoring its flag.
        self.stopped = None;
        self.mist_hooks.clear();
    }
}

api::native_mod!(FluidEffects::default(), keys: [FLUID_SIMULATION_OFF, GROUND_MIST_OFF]);

#[cfg(test)]
mod tests;
