//! Every named guest address and field offset of the game's, and the `#[repr(C)]` mirrors of its structs.
//!
//! Feature code everywhere names these, never a number: `layout::actor::LIFE.read(actor)`. Each item keeps the C's
//! comment, in plain English. A function at a fixed address of this build is a [`guest::GameFn`] here; one the builds
//! name is a [`crate::locations::Location`] instead.

pub mod action_prompt;
pub mod actors;
pub mod anim;
pub mod attach;
pub mod bridge;
pub mod camera;
pub mod debug;
pub mod engine;
pub mod fixes;
pub mod flags;
pub mod fluid_effects;
pub mod guard;
pub mod heart_protection;
pub mod hud;
pub mod invincible;
pub mod items;
pub mod magic;
pub mod map;
pub mod materials;
pub mod menus;
pub mod nav;
pub mod output;
pub mod pad;
pub mod pause;
pub mod player;
pub mod pose;
pub mod queries;
pub mod rays;
pub mod render;
pub mod rewards;
pub mod rules;
pub mod session;
pub mod skips;
pub mod songs;
pub mod spawn;
pub mod state;
pub mod state_tap;
pub mod texts;
pub mod title;
pub mod travel;
pub mod video;
pub mod watch;

/// The game builds the checked layouts here hold for: e0f3ccfa (1.1.1) and b2881798 (1.1.3).  A feature whose
/// module was checked constant by constant on the second build gates through [`holds_for`].
pub const BUILDS: [&str; 2] = ["e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348", "b28817987aebb30dd74f48b5868d084771b9fcfa"];

/// Whether `build` (its id, or exactly its first eight hex digits) is one the checked layouts hold for.
#[must_use]
pub fn holds_for(build: &str) -> bool {
    // (the site table's key shape: a whole id, or exactly eight hex digits; anything else names no build)
    if build.len() != 8 && build.len() != 40 {
        return false;
    }
    let short = build.get(..8).unwrap_or(build);
    BUILDS.iter().any(|b| b.starts_with(short))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_two_builds_hold_by_id_or_by_their_first_eight() {
        assert!(holds_for(BUILDS[0]));
        assert!(holds_for("e0f3ccfa"));
        assert!(holds_for(BUILDS[1]));
        assert!(holds_for("b2881798"));
        assert!(!holds_for(""), "no build is none of them");
        assert!(!holds_for("00000000"));
        assert!(!holds_for("e0f3"), "fewer than eight digits names no build");
        assert!(!holds_for("e0f3ccfae0f3ccfa"), "half an id names no build");
        assert!(!holds_for("E0F3CCFA"), "ids are lowercase hex");
    }
}
