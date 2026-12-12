//! What runs at each of the mod's sites (`sites.toml`).
//!
//! - [`ENGINE_CALLBACKS`]: the outcome sites' (a replace, or an entry that can return, on the game's worker threads).
//!   No handler may be set there at run time: `longshot-game` installs these at the game side's start, whether the mod
//!   runs or not, beside the core's (`game_core::engine::MOD_OUTCOME_SITES` lists them). The caption manager's two sites
//!   and the two that give its records a heap when the game has no room are reached as the game boots, before any mod
//!   starts; the rest read the run's counts ([`crate::config`]) and the
//!   Save's state, and stand aside (the game's own) while those are the game's or no Save is under way.
//! - [`HANDLERS`]: the other sites', added to each site's chain when the mod starts and taken off when it stops (its
//!   manifest's `sites`, `hooks.unsafe`). Each runs the rest of the chain after it. Two are on the core's sites, for
//!   the list's background ([`crate::pin`]): `menu.update` and `ui.paneDirty`, a hot site shared with the Widescreen
//!   mod, added only when the run has the mod's slots.

use game_sites::SiteFn;

use crate::{files, menu, pin, slots};

/// The outcome sites' engine callbacks, installed at start by `longshot-game`.
pub const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[
    ("save.captionMgrSize", slots::on_caption_mgr_size),
    ("save.captionMgrMade", slots::on_caption_mgr_made),
    ("save.captionHeap", slots::on_caption_heap),
    ("save.captionHeapLoad", slots::on_caption_heap_load),
    ("save.chooseAuto", slots::on_choose_auto),
    ("save.chooseManual", slots::on_choose_manual),
    ("save.captionRefresh", slots::on_caption_refresh),
    ("save.listRecord", menu::on_list_record),
    ("save.listBack", menu::on_list_back),
    ("save.listAnimSkip", menu::on_list_anim_skip),
    ("save.listWaitUpdate", menu::on_list_wait_update),
    ("save.fileSlot", files::on_file_slot),
    ("save.fileSlotOther", files::on_file_slot_other),
    ("save.fileSlotThird", files::on_file_slot_third),
];

/// The other sites' handlers, added while the mod runs: the site, the handler, its place among the site's handlers
/// (lowest first), and whether it is added only when the run has the mod's slots (the pin's: `ui.paneDirty` is hot).
pub const HANDLERS: &[(&str, SiteFn, i32, bool)] = &[
    ("save.cardFill", slots::on_card_fill, 0, false),
    ("save.overlayGuides", menu::on_overlay_guides, 0, false),
    ("save.listBegin", menu::on_list_begin, 0, false),
    ("save.listLoad", menu::on_list_load, 0, false),
    ("save.listOpen", menu::on_list_open, 0, false),
    ("save.listCount", menu::on_list_count, 0, false),
    ("save.listWaitOpen", menu::on_list_wait_open, 0, false),
    ("save.listName", menu::on_list_name, 0, false),
    ("save.listDecideAnim", menu::on_list_decide_anim, 0, false),
    ("save.listClose", menu::on_list_close, 0, false),
    // (the core's: the list screen's panel found; then held, after the Widescreen mod's handler at 0)
    ("menu.update", pin::on_menu_update, 10, true),
    ("ui.paneDirty", pin::on_pane_dirty, 10, true),
    // (the core's: Save as New's prompt on the pause menu's System tab, and its X)
    ("menu.update", crate::newsave::on_menu_update, 11, true),
    // (the core's: the System page's Save button found as the pause menu focuses one of its buttons)
    ("menu.focus", crate::newsave::on_focus, 10, true),
];
