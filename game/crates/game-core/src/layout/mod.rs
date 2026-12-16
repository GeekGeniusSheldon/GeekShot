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
pub mod sounds;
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

/// Whether a screen's class (`vt`, its first word, read from the game) is `class`, the address a build's table gives
/// for one of the game's screen classes.
///
/// Both sides can be 0, and neither means anything: a build whose table names no class for a feature gives 0, and a
/// screen whose word the game had not written yet reads 0. Either one, and this answers no, so the feature is simply
/// off on that build rather than matching every unread screen.
#[must_use]
pub fn is_class(vt: u64, class: u64) -> bool {
    class != 0 && vt != 0 && vt == class
}

/// ... the same for a screen that is any one of `classes` (a family a feature treats the same way).
#[must_use]
pub fn is_any_class(vt: u64, classes: &[u64]) -> bool {
    classes.iter().any(|c| is_class(vt, *c))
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

    #[test]
    fn a_class_of_0_matches_no_screen_and_a_screen_of_0_matches_no_class() {
        assert!(is_class(0x8f00_0000, 0x8f00_0000));
        assert!(!is_class(0x8f00_0000, 0), "a build whose table names no class for this feature");
        assert!(!is_class(0, 0x8f00_0000), "a screen whose first word was not read");
        assert!(!is_class(0, 0), "neither side is a class, so nothing matches");
        assert!(is_any_class(0x8f00_0100, &[0x8f00_0000, 0x8f00_0100]));
        assert!(!is_any_class(0x8f00_0100, &[0, 0]), "a family of builds naming no class");
    }
}
