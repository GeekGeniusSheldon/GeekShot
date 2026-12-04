//! The full-screen texts read aloud keep the game's own pace. After a sage's medallion the game shows their last words
//! alone on a white screen, with a voice, and closes the screen a while after the last letter: a letter's time scaled up
//! (the Text speed rule of `system/text`) closed it with the voice still speaking.
//!
//! Two handlers, both on the game's job threads, wrapping whatever else runs at their sites:
//!
//! - `text.opened`: a message box's text lookup that found its text says whether that text is one of these, by its
//!   message file (`EventFlowMsg/Dm_Awake_<sage>_Get`).
//! - `text.letterStep` (the text system mod's site), outermost: while such a text is the last one opened, the letters'
//!   time (s0) is put back to the game's after the rest of the chain, the mods' rules among it.

use core::sync::atomic::{AtomicBool, Ordering};

use game_sites::{Handler, SiteCx, SiteId, chain};

use crate::texts;

/// At `text.opened`: w0 the lookup's answer (0: it found the text), x20 the address of the file's name pointer.
const OPENED_LOOKUP: usize = 0;
const OPENED_FILE: usize = 20;
/// At `text.letterStep`: s0, the time the letters step by.
const STEP_TIME: usize = 0;

/// The last text opened is a full-screen one read aloud.
static READ_ALOUD: AtomicBool = AtomicBool::new(false);

/// Whether the message file `file` holds a full-screen text read aloud: the sages' last words.
fn read_aloud(file: &str) -> bool {
    file.strip_prefix("EventFlowMsg/Dm_Awake_").is_some_and(|rest| rest.ends_with("_Get"))
}

/// Adds the two handlers, where this build has both sites. Once, at start ([`crate::engine::install`]).
pub(crate) fn install() {
    let (Some(opened), Some(step)) = (SiteId::by_name("text.opened"), SiteId::by_name("text.letterStep")) else {
        return;
    };
    for (site, f) in [(opened, on_opened as game_sites::SiteFn), (step, on_letter_step)] {
        if let Err(e) = chain::add(site, i32::MIN, Handler::Fn(f)) {
            host_sys::log::warn(&format!("texts read aloud: {e}"));
        }
    }
}

fn on_opened(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    if g.w(OPENED_LOOKUP) == 0 {
        READ_ALOUD.store(read_aloud(&texts::name_at(g.x(OPENED_FILE))), Ordering::Relaxed);
    }
    cx.next()
}

fn on_letter_step(cx: &mut SiteCx<'_, '_>) -> i32 {
    if !READ_ALOUD.load(Ordering::Relaxed) {
        return cx.next();
    }
    let time = cx.guest().vreg(STEP_TIME);
    let answer = cx.next();
    cx.guest().set_vreg(STEP_TIME, time);
    answer
}
