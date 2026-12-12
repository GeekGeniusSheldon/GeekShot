//! The save list and the confirm, one in the other's place, inside the one Save: the list's pick opens the game's own
//! confirm over the picked slot, and the confirm's Back opens the list again, as the title's Load goes between its list
//! and its confirm (ConfirmationLoad: LoadList ⇄ LoadCheck). Save.module has no such loop: its button wait (`[41]`,
//! SeqExecuteWaitScreenButtonInputIgnoreDecideAnim) waits on one screen and ends with its answer. So while the wait's
//! answer is one that changes screen, its update (`save.listWaitUpdate`) is held and the change is made over the next
//! frames with the screens' own steps, as Save.module's own nodes make them:
//!
//! 1. the screen shown closed and unloaded (SeqExecuteCloseAndUnloadScreen's update: its close, `slot 6 (-1)`, each
//!    frame until it is closed, then the manager's unload);
//! 2. the other loaded (SeqOneShotLoadScreen: the UI module's loader, by the name's hash); the confirm set up for a save
//!    (SeqOneShotSetSaveLoadScreen, Mode Save: `+0x2ac` 0, `+0x2b0` IsTitle false, `f_83425410`);
//! 3. opened (SeqExecuteOpenScreen: `slot 5 (1)`, then its opened test each frame);
//! 4. the wait entered again (its own enter): its request is the new screen's, and the Save goes on from there as the
//!    game's own, its later nodes naming the confirm (its Save animation, the save, SaveEnd).
//!
//! The screen manager is the UI module's (`[saves.screenMgrRef]`): a screen by its name's hash through its index (`+0x48`,
//! slot 10), `+8` the count, `+0x10` the screens.

use std::sync::{Mutex, PoisonError};

use game_core::call;
use game_core::locations::Location;
use game_core::mem;
use guest::{GameFn, GuestCtx};

use crate::layout as l;
use crate::log;

/// Where a change is: closing the screen shown, loading the other, opening it, done.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Step {
    Close,
    Load,
    Open,
}

/// A change under way: to the confirm (`true`) or to the list, its step, and its frames so far.
#[derive(Debug, Clone, Copy)]
struct Change {
    to_confirm: bool,
    step: Step,
    frames: u32,
}

static CHANGE: Mutex<Option<Change>> = Mutex::new(None);

/// The frames a change may take before it gives up (the Save then goes on as the game's: the wait's own update).
const CHANGE_FRAMES: u32 = 600;

/// The confirm's mode in guest memory for its setup (a 0 word, Save), made once.
static MODE: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);

fn mode_word() -> u64 {
    use std::sync::atomic::Ordering;
    let have = MODE.load(Ordering::Acquire);
    if have != 0 {
        return have;
    }
    let Some(b) = host_sys::mem::sys_alloc(16, 16) else { return 0 };
    if !mem::write::<u32>(b, 0, 0) {
        return 0;
    }
    match MODE.compare_exchange(0, b, Ordering::AcqRel, Ordering::Acquire) {
        Ok(_) => b,
        Err(other) => other,
    }
}

// ---- the screens, as the Sequence's screen nodes reach them

/// The screen manager, 0 none.
fn manager() -> u64 {
    mem::read_ptr(Location::saves_screenMgrRef.addr(), 0).and_then(|p| mem::read_ptr(p, 0)).unwrap_or(0)
}

/// A virtual function of `obj` (its vtable's byte offset `slot`), 0 none.
fn virt(obj: u64, slot: u64) -> u64 {
    mem::read_ptr(obj, 0).and_then(|vt| mem::read_ptr(vt, slot)).unwrap_or(0)
}

fn call_addr(g: &mut GuestCtx<'_>, f: u64, args: &[u64], what: &'static str) -> Option<u64> {
    if f == 0 {
        return None;
    }
    let f = call::fixed(GameFn(f), what).ok()?;
    g.call(f, args).ok()
}

/// The screen loaded under the name's hash, 0 none.
pub fn screen(g: &mut GuestCtx<'_>, hash: u32) -> u64 {
    let m = manager();
    let index = mem::read_ptr(m, l::MGR_INDEX).unwrap_or(0);
    if m == 0 || index == 0 {
        return 0;
    }
    let Some(i) = call_addr(g, virt(index, l::INDEX_FIND), &[index, u64::from(hash)], "the screens' index") else {
        return 0;
    };
    let count = mem::read::<u32>(m, l::MGR_COUNT).unwrap_or(0);
    let i = if (i as u32) < count { u64::from(i as u32) } else { 0 };
    mem::read_ptr(m, l::MGR_SCREENS).and_then(|s| mem::read_ptr(s, 8 * i)).unwrap_or(0)
}

/// One frame of a screen's close and unload: true once it is gone.
fn close_step(g: &mut GuestCtx<'_>, hash: u32) -> bool {
    let s = screen(g, hash);
    if s == 0 {
        return true;
    }
    let closed = call::at(g, Location::saves_screenClosed, &[s]).is_ok_and(|r| r & 1 != 0);
    let held = mem::read::<u16>(s, l::SCREEN_HELD).unwrap_or(0) & l::SCREEN_HELD_BIT != 0;
    if closed && !held {
        let unloader = mem::read_ptr(Location::saves_screenUnloader.addr(), 0).unwrap_or(0);
        let _ = call::at(g, Location::saves_screenUnload, &[unloader, u64::from(hash)]);
        return true;
    }
    let _ = call_addr(g, virt(s, l::SCREEN_CLOSE), &[s, u64::from(u32::MAX)], "a screen's close");
    false
}

/// A screen loaded (when it is not), as SeqOneShotLoadScreen loads it.
fn load(g: &mut GuestCtx<'_>, hash: u32) {
    if screen(g, hash) != 0 {
        return;
    }
    let module = mem::read_ptr(Location::saves_uiModuleRef.addr(), 0).and_then(|p| mem::read_ptr(p, 0)).unwrap_or(0);
    let loader = mem::read_ptr(module, l::UI_LOADER).unwrap_or(0);
    if module != 0 && loader != 0 {
        let _ = call::at(g, Location::saves_screenLoad, &[loader, u64::from(hash), 0]);
    }
}

/// The confirm set up for a save, as SeqOneShotSetSaveLoadScreen sets it (Mode Save, not the title's).
fn confirm_setup(g: &mut GuestCtx<'_>, s: u64) -> bool {
    let mode = mode_word();
    mode != 0
        && mem::write::<u32>(s, l::CONFIRM_MODE, 0)
        && mem::write::<u8>(s, l::CONFIRM_IS_TITLE, 0)
        && call::at(g, Location::saves_confirmSetup, &[s, mode, 0]).is_ok()
}

// ---- the change

/// The confirm's mode word made now (`false` when the system region is full), before the list takes the confirm's
/// place: without it the confirm could not be set up for a save, so the Save keeps the game's own confirm.
#[must_use]
pub fn reserve() -> bool {
    mode_word() != 0
}

/// A change asked for, to start at the wait's next update.
pub fn begin(to_confirm: bool) {
    *CHANGE.lock().unwrap_or_else(PoisonError::into_inner) = Some(Change { to_confirm, step: Step::Close, frames: 0 });
}

/// Whether a change is under way.
#[must_use]
pub fn busy() -> bool {
    CHANGE.lock().unwrap_or_else(PoisonError::into_inner).is_some()
}

/// What one frame of the change did.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Progress {
    /// Still changing: the wait is held.
    Going,
    /// The new screen is open: the wait is to be entered again on it.
    Opened {
        /// The confirm opened (else the list).
        to_confirm: bool,
    },
    /// It did not finish: the wait goes on as the game's.
    Failed,
}

/// One frame of the change under way (at the wait's update). The lock is not held while the game is called (a call
/// may reach the mod's other sites).
pub fn step(g: &mut GuestCtx<'_>, on_list_open: impl FnOnce()) -> Progress {
    let Some(mut c) = *CHANGE.lock().unwrap_or_else(PoisonError::into_inner) else { return Progress::Failed };
    c.frames += 1;
    let (from, to) = if c.to_confirm { (l::H_LIST, l::H_CONFIRM) } else { (l::H_CONFIRM, l::H_LIST) };
    let mut done = None;
    if c.frames > CHANGE_FRAMES {
        log::say(format!("save menu: the screen change ({c:?}) did not finish: left as it is"));
        done = Some(Progress::Failed);
    } else {
        match c.step {
            Step::Close => {
                if close_step(g, from) {
                    load(g, to);
                    c.step = Step::Load;
                }
            }
            Step::Load => {
                let s = screen(g, to);
                if s != 0 {
                    if c.to_confirm {
                        if !confirm_setup(g, s) {
                            log::say("save menu: the confirm's setup failed".to_owned());
                        }
                    } else {
                        on_list_open();
                    }
                    let _ = call_addr(g, virt(s, l::SCREEN_OPEN), &[s, 1], "a screen's open");
                    c.step = Step::Open;
                }
            }
            Step::Open => {
                let s = screen(g, to);
                if s != 0 && call::at(g, Location::saves_screenOpened, &[s]).is_ok_and(|r| r & 1 != 0) {
                    done = Some(Progress::Opened { to_confirm: c.to_confirm });
                }
            }
        }
    }
    *CHANGE.lock().unwrap_or_else(PoisonError::into_inner) = if done.is_some() { None } else { Some(c) };
    done.unwrap_or(Progress::Going)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::Ordering;

    #[test]
    fn a_full_system_region_makes_no_mode_word_and_a_later_one_is_made_once() {
        host_sys::fake::reset();
        MODE.store(0, Ordering::Release);
        host_sys::fake::set_sys_fail(true);
        assert!(!reserve(), "no memory: the Save keeps the game's confirm");
        assert_eq!(MODE.load(Ordering::Acquire), 0);
        host_sys::fake::set_sys_fail(false);
        assert!(reserve());
        let made = MODE.load(Ordering::Acquire);
        assert!(made != 0 && mem::read::<u32>(made, 0) == Some(0), "Mode Save, a 0 word");
        assert!(reserve());
        assert_eq!(MODE.load(Ordering::Acquire), made, "made once");
    }
}
