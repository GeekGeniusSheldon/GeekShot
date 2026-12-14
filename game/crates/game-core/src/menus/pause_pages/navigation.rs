//! A caption click supplies the destination to the game's next accepted shoulder turn.
//! The game still owns its page focus, header highlight, and directional cue.

use std::cmp::Ordering;

use game_sites::SiteCx;

use crate::layout::menus as at;
use crate::menus::trace;

use super::{PageId, STOCK_PAGES, carousel, header, index, registered};

/// Use only the destination's incoming animation, regardless of how many tabs were skipped.
fn entry_from(from: PageId, destination: PageId) -> PageId {
    let from = index(from);
    let to = index(destination);
    match to.cmp(&from) {
        Ordering::Less => STOCK_PAGES[to + 1].id,
        Ordering::Greater => STOCK_PAGES[to - 1].id,
        Ordering::Equal => destination,
    }
}

fn page_by_category(category: u32) -> Option<PageId> {
    STOCK_PAGES.iter().find(|p| p.native_category == category).map(|p| p.id)
}

/// The pause menu's native turn, after it chose the next category and before it stores it.
pub(in crate::menus) fn on_turn(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let screen = g.x(at::TURN_SCREEN_REG);
    let from = g.w(at::TURN_FROM_REG);
    let step = g.w(at::TURN_TARGET_REG);
    let Some((from, step)) = page_by_category(from).zip(page_by_category(step)) else { return 0 };
    let now = registered::turn_time(host_sys::time::now_ns());
    let to = registered::native_turn(screen, from, step, now);
    let entry = if to == step { from } else { entry_from(from, to) };
    if to != step {
        g.set_w(at::TURN_TARGET_REG, STOCK_PAGES[index(to)].native_category);
        g.set_w(at::TURN_FROM_REG, STOCK_PAGES[index(entry)].native_category);
        if trace() {
            host_sys::log::info(&format!("menu: native pause tab jump to {to:?}"));
        }
    }
    carousel::turn(screen, from, to, entry, now);
    header::focus(screen, to);
    0
}

#[cfg(test)]
mod tests {
    use super::*;
    use PageId::{Collection, Equipment, Items, System};

    #[test]
    fn a_jump_reuses_the_destination_entry_for_its_direction() {
        assert_eq!(entry_from(Collection, System), Items);
        assert_eq!(entry_from(System, Collection), Equipment);
        assert_eq!(entry_from(Items, Collection), Equipment);
        assert_eq!(entry_from(Equipment, Items), Equipment);
    }
}
