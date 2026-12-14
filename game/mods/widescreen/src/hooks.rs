//! Pause rendering uses the same native pane transforms and picture draws as Widescreen.
//! Install each hook once at startup. Only the optional planner and title effects follow
//! the Widescreen switch.

use crate::sites;
use game_sites::SiteFn;

/// Shared pause hooks installed by the native registry before the first frame.
pub const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[
    ("ui.paneNoParent", sites::pane_no_parent),
    ("ui.paneParent", sites::pane_parent),
    ("ui.panePlaced", sites::pane_placed),
    ("ui.pictureConstants", sites::picture_constants),
    ("ui.pictureDraw", sites::picture_draw),
];
