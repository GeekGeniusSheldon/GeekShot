//! Grass, a system mod: how far the short grass blades reach (#2434: it was the renderer's, `gpu/vk/grass_distance.h`).
//!
//! **Grass distance** (`grass_distance`: Game's, 2x, 3x, 4x). The game draws the short decorative blades (Kokiri
//! Forest's tufts, the moss on its stones) from patches that compute programs hand out around Link within a radius (22
//! m, 30 m in Zora's Domain), and fades each blade out by its distance in the programs that draw it (12 to 22 m). The
//! foliage view makes the three for each view every frame, in the block it then copies to the view's constants (the
//! radius their word 75, the fades' reciprocals words 46 and 47): the mod's site [`SITE`] is just before that copy
//! (`sites.toml`), where [`scale_view`] makes the radius n times as large and both fades n times as far. Every program
//! the game picks reads them from there: the patch picker's and the GPU culling's 16 variants, which it switches
//! between (a sword swing's first frames, for one), 4 small cell-culling programs, and the 24 programs that draw the
//! blades. Before, a hook on each program's copy of the words missed the variants it didn't name, and the blades past
//! the game's reach flashed out on the frames one ran (#4186, then the Lost Woods, Kokiri Forest, the Sacred Forest
//! Meadow and Zora's River). At Game's the site changes nothing.
//!
//! The simulated turf around Link (#2772: its renderer, preset, density, reach and fade) is the renderer's, its rows
//! system/graphics' settings (`gpu/vk/settings/sim_turf.cpp`); the per-area turf profiles this mod tuned before are gone
//! with the renderer's page that had them.

use api::mods::{Mod, ModCx, ModError};
use api::services::LogLevel;
use api::settings::Publish;
use game_core::mem;
use game_sites::SiteCx;
use std::sync::{
    Arc,
    atomic::{AtomicBool, AtomicU32, Ordering},
};

/// The mod's id.
pub const ID: &str = "system/grass";

/// Grass distance's key.
pub const GRASS_DISTANCE: &str = "grass_distance";

// The flower update applies the same blend twice around a length limit and feeds the result into the next
// frame. Short steps weaken the correction until the flowers lie flat. Keep the 60 Hz minimum in this
// program's copy of the foliage view. Other plants share the view, and damping still follows elapsed time.
const FLOWER_UPDATE: u64 = 0x7650_519f_88e5_9b19;
const FLOWER_BLEND_60: f32 = 1.0 - 0.866;

/// The mod's site, where the foliage view has made the radius and the fades for a view (its `sites.toml`).
pub const SITE: &str = "foliage.grassReach";

/// Where the radius is on the foliage view's stack at [`SITE`] (word 75 of the view's constants).
pub const RADIUS: u64 = 0x204;

/// Where the fades' reciprocals are on its stack (words 46 and 47).
pub const FADES: [u64; 2] = [0x190, 0x194];

/// The reach Grass distance's choice gives: 1 (Game's), 2, 3 or 4 times the game's; anything else the game's.
#[must_use]
pub fn reach(choice: i64) -> f32 {
    match choice {
        1..=3 => (choice + 1) as f32,
        _ => 1.0,
    }
}

/// The view's words on the foliage view's stack (`sp`) at [`SITE`] made `reach` times as far: the radius times it,
/// the fades' reciprocals divided by it. A word that is not a positive number is left as it is, as is every word at
/// the game's reach. The view makes them again from the game's own values each time, so nothing compounds.
pub fn scale_view(sp: u64, reach: f32) {
    if reach == 1.0 || !reach.is_finite() || reach <= 0.0 {
        return;
    }
    let scale = |offset: u64, by: f32| {
        if let Some(v) = mem::read::<f32>(sp, offset).filter(|v| v.is_finite() && *v > 0.0) {
            let _ = mem::write(sp, offset, v * by);
        }
    };
    scale(RADIUS, reach);
    for fade in FADES {
        scale(fade, 1.0 / reach);
    }
}

/// The mod: the reach its site scales by, which the foliage view's worker reads.
#[derive(Debug, Default)]
pub struct Grass {
    revision: usize,
    reach: Arc<AtomicU32>,
}

fn int(cx: &mut ModCx<'_>, key: &str) -> i64 {
    cx.settings().get(key).map(|v| i64::of_value(&v)).unwrap_or(0)
}

impl Grass {
    /// The reach made to follow the setting (and the view distance preset, for Auto).
    fn follow_reach(&mut self, cx: &mut ModCx<'_>) {
        self.revision = api::settings::view_distance::revision();
        let reach = reach(api::settings::view_distance::resolve(
            3,
            int(cx, GRASS_DISTANCE),
            api::settings::view_distance::current(),
        ));
        if self.reach.swap(reach.to_bits(), Ordering::Relaxed) != reach.to_bits() {
            host_sys::log::info(&format!("grass: Grass distance {reach}x"));
        }
    }
}

impl Mod for Grass {
    fn start(&mut self, cx: &mut ModCx<'_>) -> Result<(), ModError> {
        cx.api.require(api::bindings::Permission::HooksUnsafe)?;
        self.reach.store(1.0_f32.to_bits(), Ordering::Relaxed);
        self.follow_reach(cx);
        let reach = self.reach.clone();
        let seen = AtomicBool::new(false);
        let handler = move |scx: &mut SiteCx<'_, '_>| {
            let answer = scx.next();
            let sp = scx.guest().sp();
            let word = |o| mem::read::<f32>(sp, o).unwrap_or(f32::NAN);
            // (once: the game's words where the site reads them and the radius made, to check a build's site against;
            // a load first, so that the hits after the first write nothing shared)
            let first = !seen.load(Ordering::Relaxed) && !seen.swap(true, Ordering::Relaxed);
            let game = first.then(|| [word(RADIUS), word(FADES[0]), word(FADES[1])]);
            scale_view(sp, f32::from_bits(reach.load(Ordering::Relaxed)));
            if let Some([r, a, b]) = game {
                host_sys::log::info(&format!(
                    "grass: the foliage view's radius {r}, fades {a} {b}; the radius made {}",
                    word(RADIUS)
                ));
            }
            answer
        };
        let _ = cx.api.site_handler(SITE, 0, Arc::new(handler))?;
        if let Err(e) = cx.api.gfx().constant_minimum(FLOWER_UPDATE, 3, 42, FLOWER_BLEND_60) {
            cx.api.log(LogLevel::Warn, &format!("could not correct flower motion above 60 FPS: {e}"));
        }
        Ok(())
    }

    fn frame(&mut self, cx: &mut ModCx<'_>) {
        if self.revision != api::settings::view_distance::revision() {
            self.follow_reach(cx);
        }
    }
    fn setting_changed(&mut self, cx: &mut ModCx<'_>, key: &str) {
        if key == GRASS_DISTANCE {
            self.follow_reach(cx);
        }
    }
}

api::native_mod!(Grass::default(), keys: [GRASS_DISTANCE]);

#[cfg(test)]
mod tests;
