//! Palette load notifications go from the game's resource workers to the fog renderer. Only the renderer edits
//! palette fields, after checking the current resource and its Ground and Sky links.

use std::mem;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, PoisonError};

use game_sites::{SiteId, chain};

const MAX_PENDING: usize = 1024;

struct Pending {
    roots: Vec<u64>,
    overflow: bool,
}

static PENDING: Mutex<Pending> = Mutex::new(Pending { roots: Vec::new(), overflow: false });
static HAS_PENDING: AtomicBool = AtomicBool::new(false);

fn linked(cx: &mut chain::SiteCx<'_, '_>) -> i32 {
    let root = cx.guest().x(20);
    if root == 0 {
        return 0;
    }
    let mut pending = PENDING.lock().unwrap_or_else(PoisonError::into_inner);
    if !pending.overflow && !pending.roots.contains(&root) {
        if pending.roots.len() < MAX_PENDING {
            pending.roots.push(root);
        } else {
            pending.roots.clear();
            pending.overflow = true;
        }
        HAS_PENDING.store(true, Ordering::Release);
    }
    0
}

pub(crate) fn install() {
    if let Some(site) = SiteId::by_name("fog.paletteLinked") {
        chain::install_engine(site, chain::Handler::Fn(linked));
    }
}

/// Take one pending fog palette address. Zero means the queue is empty. UINT64_MAX means a burst filled the queue
/// and the renderer should perform one bounded discovery pass.
#[unsafe(no_mangle)]
pub extern "C" fn game_fog_palette_next() -> u64 {
    if !HAS_PENDING.load(Ordering::Acquire) {
        return 0;
    }
    let mut pending = PENDING.lock().unwrap_or_else(PoisonError::into_inner);
    let address = if mem::take(&mut pending.overflow) { u64::MAX } else { pending.roots.pop().unwrap_or(0) };
    if pending.roots.is_empty() {
        HAS_PENDING.store(false, Ordering::Release);
    }
    address
}
