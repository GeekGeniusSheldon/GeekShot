//! The pulse can run on a worker. It only needs the latest setting.
use std::sync::atomic::{AtomicBool, Ordering};

use game_sites::{SiteCx, SiteFn};

pub(crate) static DISABLED: AtomicBool = AtomicBool::new(false);

/// The jump rejoins Link's update after the pulse without changing registers.
pub const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[("player.heartAlert", skip_pulse)];

fn skip_pulse(_: &mut SiteCx<'_, '_>) -> i32 {
    i32::from(DISABLED.load(Ordering::Relaxed))
}
