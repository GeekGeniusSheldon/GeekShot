//! Grass, a system mod: how far the short grass blades reach (#2434: it was the renderer's, `gpu/vk/grass_distance.h`).
//!
//! **Grass distance** (`grass_distance`: Game's, 2x, 3x, 4x). The game draws the short decorative blades (Kokiri
//! Forest's tufts, the moss on its stones) from patches a compute program picks around Link, whose scene buffer's word
//! 75 is the radius (22 m), or where that one doesn't run (Zora's Domain, Hyrule Field by its walls) from the game's
//! GPU culling, which hands them out within the same word 75 (30 m in Zora's Domain, 22 m in Hyrule Field), or, on the
//! 4 frames a sword swing starts, from that culling's variant in its place: all three are scaled, or the fades moved
//! past a radius left alone and whole patches popped in at its edge (#4186: for a swing's first frames). Each blade
//! then goes through a random cut by its distance in both programs that draw it, words 46 and 47 of their scene
//! buffer giving a fade from 12 to 22 m. At n times the reach the radius is n times as large and both fades n times as
//! far: [`PROGRAMS`], each word a `gfx.programs.scaleConstant` hook on the copy the
//! GPU reads (never the game's memory), `reciprocal` on the fades' words, which hold a reciprocal. At Game's the mod
//! holds no hook, so the renderer copies nothing.
//!
//! The simulated turf around Link (#2772: its renderer, preset, density, reach and fade) is the renderer's, its rows
//! system/graphics' settings (`gpu/vk/settings/sim_turf.cpp`); the per-area turf profiles this mod tuned before are gone
//! with the renderer's page that had them.

use api::mods::{Mod, ModCx, ModError};
use api::settings::Publish;
use api::value::Handle;

/// The mod's id.
pub const ID: &str = "system/grass";

/// Grass distance's key.
pub const GRASS_DISTANCE: &str = "grass_distance";

/// A word of a program's scene buffer (its `c3`) that Grass distance scales.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ProgramWord {
    /// The program's key, as the renderer's log names it.
    pub program: &'static str,
    /// The word in `c3`.
    pub word: u32,
    /// The word holds a reciprocal (a fade's): divided by the reach.
    pub reciprocal: bool,
}

/// The scene buffer the words are in (`c3`).
pub const BUFFER: u32 = 3;

/// The short blades' words: the radius in the patch picker, in the game's GPU culling and in that culling's variant,
/// which runs in its place on the frames a sword swing starts (72de3bd84b077cc1, the same word 75 of the same scene
/// buffer: unscaled, the blades past the game's reach flashed out for those frames, #4186), and both drawing programs'
/// two fades.
pub const PROGRAMS: [ProgramWord; 7] = [
    ProgramWord { program: "383a566958350efe", word: 75, reciprocal: false },
    ProgramWord { program: "b612216258832b9c", word: 75, reciprocal: false },
    ProgramWord { program: "72de3bd84b077cc1", word: 75, reciprocal: false },
    ProgramWord { program: "43ec86f35fd937b9", word: 46, reciprocal: true },
    ProgramWord { program: "43ec86f35fd937b9", word: 47, reciprocal: true },
    ProgramWord { program: "8a8304edb7bdf4bf", word: 46, reciprocal: true },
    ProgramWord { program: "8a8304edb7bdf4bf", word: 47, reciprocal: true },
];

/// The reach Grass distance's choice gives: 1 (Game's), 2, 3 or 4 times the game's; anything else the game's.
#[must_use]
pub fn reach(choice: i64) -> f64 {
    match choice {
        1..=3 => (choice + 1) as f64,
        _ => 1.0,
    }
}

/// A hook's options for `scaleConstant`.
#[must_use]
pub fn hook_options(w: &ProgramWord, factor: f64) -> serde_json::Value {
    serde_json::json!({ "buffer": BUFFER, "word": w.word, "factor": factor, "reciprocal": w.reciprocal })
}

/// The mod: the Grass distance hooks (none at Game's).
#[derive(Debug, Default)]
pub struct Grass {
    revision: usize,
    hooks: Vec<Handle>,
    reach: f64,
}

fn int(cx: &mut ModCx<'_>, key: &str) -> i64 {
    cx.settings().get(key).map(|v| i64::of_value(&v)).unwrap_or(0)
}

impl Grass {
    /// The hooks made to follow the reach: released at Game's, made at the first other, their factor set after.
    fn follow_reach(&mut self, cx: &mut ModCx<'_>) {
        self.revision = api::settings::view_distance::revision();
        let reach = reach(api::settings::view_distance::resolve(
            3,
            int(cx, GRASS_DISTANCE),
            api::settings::view_distance::current(),
        ));
        if reach == self.reach && (reach == 1.0 || !self.hooks.is_empty()) {
            return;
        }
        self.reach = reach;
        let mut gfx = cx.api.gfx();
        if reach == 1.0 {
            for h in self.hooks.drain(..) {
                gfx.release_hook(h);
            }
            return;
        }
        if self.hooks.is_empty() {
            for w in &PROGRAMS {
                match gfx.scale_constant(w.program, &hook_options(w, reach)) {
                    Ok(h) => self.hooks.push(h),
                    Err(e) => host_sys::log::warn(&format!("grass: program {} word {}: {e}", w.program, w.word)),
                }
            }
        } else {
            for &h in &self.hooks {
                if let Err(e) = gfx.set_factor(h, reach) {
                    host_sys::log::warn(&format!("grass: a hook's factor: {e}"));
                }
            }
        }
        host_sys::log::info(&format!("grass: Grass distance {reach}x"));
    }
}

impl Mod for Grass {
    fn start(&mut self, cx: &mut ModCx<'_>) -> Result<(), ModError> {
        self.reach = 1.0;
        self.follow_reach(cx);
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
