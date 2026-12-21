//! The full-screen texts read aloud keep the game's own pace, whatever a Text speed rule makes of a letter's time:
//! their screen closes a while after its last letter, so a faster text cuts its voice off.

use game_sites::{Handler, SiteCx, SiteId, chain};
use guest::{Ctx, GuestCtx};
use host_sys::fake;

const NAMES: u64 = 0x8300_0000;

/// Stands in for the text system mod's rule at Instant: the letters' time scaled, before the rest of the chain.
fn instant(cx: &mut SiteCx<'_, '_>) -> i32 {
    let time = cx.guest().vreg_f32(0);
    cx.guest().set_vreg_f32(0, time * 1e6);
    cx.next()
}

/// A message box's text lookup of `file` answering `result` (0: found).
fn opened(file: &str, result: u64) {
    fake::write(NAMES + 0x100, file.as_bytes());
    fake::write(NAMES + 0x100 + file.len() as u64, &[0]);
    fake::write_u64(NAMES, NAMES + 0x100);
    let mut raw = Ctx::zeroed();
    let mut g = GuestCtx::new(&mut raw);
    g.set_x(0, result);
    g.set_x(20, NAMES);
    chain::fake_hit(SiteId::by_name("text.opened").expect("the site"), &mut raw);
}

/// The time a letter step of a 60th is left with.
fn step() -> f32 {
    let mut raw = Ctx::zeroed();
    GuestCtx::new(&mut raw).set_vreg_f32(0, 0.25);
    chain::fake_hit(SiteId::by_name("text.letterStep").expect("the site"), &mut raw);
    GuestCtx::new(&mut raw).vreg_f32(0)
}

#[test]
fn a_full_screen_text_read_aloud_keeps_the_games_pace() {
    fake::reset();
    fake::map(NAMES, 0x1000);
    game_core::engine::install(game_core::engine::Wiring { save_request: || {}, save_withdrawn: || {} });
    let site = SiteId::by_name("text.letterStep").expect("the site");
    chain::add(site, chain::order::MOD as i32 + 0x1_0000, Handler::Fn(instant)).expect("a handler");

    let fast = 0.25 * 1e6;
    assert!((step() - fast).abs() < 1.0, "before any message: the rule's speed");
    for sage in ["Forest", "Fire", "Water", "Shadow", "Spirit"] {
        opened(&format!("EventFlowMsg/Dm_Awake_{sage}_Get"), 0);
        assert!((step() - 0.25).abs() < 1e-6, "{sage}: the game's own time");
    }
    opened("EventFlowMsg/Dm_SY_Get", 1);
    assert!((step() - 0.25).abs() < 1e-6, "a lookup that failed shows nothing new");
    for other in ["EventFlowMsg/Dm_SY_Get", "EventFlowMsg/Dm_Awake_Forest", "EventFlowMsg/Npc_Kokiri_Mido_Child"] {
        opened(other, 0);
        assert!((step() - fast).abs() < 1.0, "{other}: the rule's speed again");
    }
}
