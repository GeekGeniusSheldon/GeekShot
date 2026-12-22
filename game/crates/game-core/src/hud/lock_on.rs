//! The game's lock-on cursor hidden for a mod (`longshot/ui`'s `setHudVisibility("lockOn", false)`), the rest of the
//! HUD as it is: docs/dev/reference/camera.md#the-lock-on-cursor.
//!
//! The cursor has two parts. The four arrows round the target are the attention system's own effects, drawn in the 3D
//! scene: its update works out whether its cursor is hidden and gives the effects alpha 0 while it is, their fade
//! otherwise. The site `hud.lockOnHidden` (an inline `or_u32` rule, never a call) sets that answer while the value
//! [`VALUE`] is 1, on whatever thread the update runs. The 2D screen (UIAttentionLockOnScreen) is undrawn screen by
//! screen as `hideGameHud`'s screens are: the widescreen mod's update wrap collapses its projection while [`hidden`].
//!
//! Set by the main thread (the camera service publishes the newest request of every mod's); read on any thread.

use std::sync::atomic::{AtomicBool, Ordering};

use game_sites::rules::{self, ValueId};

/// The site whose rule hides the cursor's effects.
pub const SITE: &str = "hud.lockOnHidden";
/// The HUD screens' update wrap, where the 2D lock-on screen is left undrawn (the widescreen mod's `hud_update_begin`).
pub const SCREEN_SITE: &str = "hud.screenUpdate";
/// The value its rule reads: 1 hides, 0 leaves the game's own answer.
pub const VALUE: &str = "hud.lockOnHidden";

static HIDDEN: AtomicBool = AtomicBool::new(false);
#[cfg(any(test, feature = "fake"))]
thread_local! {
    /// This thread's fake game's build lacks the cursor's sites ([`lack_for_tests`]).
    static LACKING: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
}

/// Whether this game build places the cursor's two sites, the arrows' and the 2D screen's: without either, the element
/// is refused (`NotAvailableError`) rather than hiding one part alone.
#[must_use]
pub fn available() -> bool {
    #[cfg(any(test, feature = "fake"))]
    if LACKING.get() {
        return false;
    }
    game_sites::placed(SITE) && game_sites::placed(SCREEN_SITE)
}

/// This thread's fake game's build without the cursor's sites (`lacking`: `allowHideLockOn(false)`), or with it again.
#[cfg(any(test, feature = "fake"))]
pub fn lack_for_tests(lacking: bool) {
    LACKING.set(lacking);
}

/// The cursor hidden (`true`) or left to the game (`false`): the rule's value and the 2D screen's.
pub fn hide(on: bool) {
    HIDDEN.store(on, Ordering::Relaxed);
    if let Some(v) = ValueId::by_name(VALUE) {
        rules::set_value(v, u64::from(on));
    }
}

/// Whether a mod hides the cursor now.
#[must_use]
pub fn hidden() -> bool {
    HIDDEN.load(Ordering::Relaxed)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A hide sets the rule's value to 1 and the 2D screen's flag; a show puts both back to 0.
    #[test]
    fn a_hide_sets_the_rule_s_value_and_a_show_clears_it() {
        let v = ValueId::by_name(VALUE).expect("the core's [[value]] hud.lockOnHidden");
        hide(true);
        assert!(hidden());
        assert_eq!(rules::value(v), 1);
        hide(false);
        assert!(!hidden());
        assert_eq!(rules::value(v), 0);
    }
}
