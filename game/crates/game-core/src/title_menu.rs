//! The title screen's Continue taken over by a mod, and a save loaded from the title for it.
//!
//! The title waits for one of its buttons, then a selector on the decided button's name goes on. Both are reached at the
//! wait request's sites:
//! - **A press** ([`on_name`], at `save.listName`, the decided name just written): while a mod has taken Continue, its
//!   name is changed to one the selector does not know, so the title waits again, and the press is counted for the mod.
//!   Only where a load could follow: on a title the game shows a save on (with none, the first button is New Game),
//!   whose graph has the route ([`Route`]). Anywhere else the button is the game's.
//! - **A load** is made in two halves. [`step`], on the main thread (where a release is too, so neither runs inside the
//!   other), picks the slot as the save list's card picks it ([`crate::title::pick`]). Then [`answer`], at
//!   `save.listBack`, before the request looks for a decided button, points the loaded graph's Continue case at the
//!   saved-game load and answers the wait with Continue: memory writes alone, under the lock. The next time that graph
//!   waits, the case is put back, so the game's own Continue opens its save list again.
//!
//! A load needs the Continue button's part to answer with, which a press gives: it works from the mod's own menu, opened
//! by that press, until the player chooses another button or leaves the title.

use std::sync::{Mutex, PoisonError};

use game_sites::chain::{self, Handler};
use game_sites::{SiteCx, SiteId};
use guest::GuestCtx;

use crate::call::Caller;
use crate::layout::title as layout;
use crate::locations::Location;
use crate::mem;
use crate::title::{self, Pick};

/// The name the title's selector knows Continue by.
const CONTINUE: &str = "Pa_Button_00";
/// A name it does not know: its last case, which goes back to the wait.
const NOTHING: &str = "Pa_Longshot";
/// The title graph's file name.
const MODULE: &str = "NormalTitle.module";

/// A wait node's request.
const WAIT_REQ: u64 = 32;
/// A request's decided button name `{text, length i32, capacity i32}`.
const REQ_NAME: u64 = 40;
/// A request's decided part.
const REQ_PART: u64 = 184;
/// A node's graph instance (`[+16]` the file, `[[+16]+16]` its bytes).
const NODE_INST: u64 = 8;
/// An `.ainb` file's magic, "AIB ".
const AINB_MAGIC: u32 = 0x2042_4941;
/// Its string pool's offset.
const AINB_POOL: u64 = 0x24;
/// Its file name's offset into the pool.
const AINB_NAME: u64 = 8;
/// The most of a loaded graph read (the title's is 23 KB), a page at a time.
const GRAPH_PAGES: u64 = 16;
const PAGE: usize = 0x1000;
/// The caption manager's "a save exists", the Normal Quest's and Master Quest's, and the byte that is 1 in Master
/// Quest mode: what the title shows Continue by.
const HAS_SAVE: u64 = 142;
const HAS_SAVE_MQ: u64 = 143;
const MQ_MODE: u64 = 145;

/// Where in a title graph's bytes to write, and the value, to make Continue load
/// (`content::ainb::title::continue_route`, which this crate does not hold).
pub type Route = fn(&[u8]) -> Option<(usize, u32)>;

/// Who has Continue.
#[derive(Debug, Clone, Copy)]
pub struct Owner {
    /// Its key, not 0.
    pub key: u64,
    /// The graph's change for a load.
    pub route: Route,
}

/// A press of Continue: the title's wait node, its graph's bytes, and the button's part.
#[derive(Debug, Clone, Copy)]
struct Press {
    node: u64,
    graph: u64,
    part: u64,
}

/// A load asked for.
#[derive(Debug, Clone, Copy)]
struct Load {
    slot: u32,
    /// The slot is selected: the wait may be answered.
    picked: bool,
}

/// The word a load wrote into a loaded graph.
#[derive(Debug, Clone, Copy)]
struct Patch {
    graph: u64,
    at: u64,
    old: u32,
    new: u32,
}

#[derive(Debug)]
struct State {
    owner: Option<Owner>,
    /// Presses not yet taken.
    presses: u32,
    pressed: Option<Press>,
    load: Option<Load>,
    patched: Option<Patch>,
}

static STATE: Mutex<State> = Mutex::new(State { owner: None, presses: 0, pressed: None, load: None, patched: None });

fn state() -> std::sync::MutexGuard<'static, State> {
    STATE.lock().unwrap_or_else(PoisonError::into_inner)
}

/// Adds the press's handler: false when this game build has not the site.
pub fn install() -> bool {
    SiteId::by_name("save.listName").is_some_and(|site| chain::add(site, 5, Handler::Fn(on_name)).is_ok())
}

/// Whether this game build has what the title menu needs.
#[must_use]
pub fn available() -> bool {
    title::this_build() && ["save.listName", "save.listBack"].iter().all(|s| game_sites::placed(s))
}

/// Gives Continue to `owner`: false when another has it.
#[must_use]
pub fn take(owner: Owner) -> bool {
    let mut s = state();
    if s.owner.is_some_and(|o| o.key != owner.key) {
        return false;
    }
    s.owner = Some(owner);
    true
}

/// Gives Continue back to the game, if `key` has it. A load not yet answered is dropped.
pub fn release(key: u64) {
    let mut s = state();
    if s.owner.is_some_and(|o| o.key == key) {
        s.owner = None;
        s.presses = 0;
        s.pressed = None;
        s.load = None;
    }
}

/// The player left the title: the last press is no longer one to load after, nor one to tell the mod of if it has not
/// heard it yet.
pub fn forget() {
    expire(&mut state());
}

fn expire(s: &mut State) {
    s.presses = 0;
    s.pressed = None;
    s.load = None;
}

/// The presses of `key`'s Continue since the last call.
pub fn presses(key: u64) -> u32 {
    let mut s = state();
    if s.owner.is_some_and(|o| o.key == key) { std::mem::take(&mut s.presses) } else { 0 }
}

/// Asks for the save in `slot` to be loaded: false when Continue has not been chosen on this title.
#[must_use]
pub fn load(slot: u32) -> bool {
    let mut s = state();
    if s.pressed.is_none() {
        return false;
    }
    s.load = Some(Load { slot, picked: false });
    true
}

/// Once a frame on the main thread: the slot asked for selected, the game's code called with the lock let go.
pub fn step(caller: &mut impl Caller) {
    let Some(slot) = state().load.filter(|l| !l.picked).map(|l| l.slot) else { return };
    let picked = title::pick(caller, None, slot, 50, false);
    settle(&mut state(), slot, picked);
}

/// What the pick of `slot` came to, if that load is still asked for: the press may have expired while the pick ran
/// (another button chosen, on the game's worker thread), and then nothing brings its load back.
fn settle(s: &mut State, slot: u32, picked: Pick) {
    let Some(load) = s.load.as_mut().filter(|l| l.slot == slot) else { return };
    match picked {
        Pick::NotYet | Pick::Unready => {}
        Pick::Picked => load.picked = true,
        Pick::FellBack { .. } => s.load = None,
        Pick::Cannot(why) => {
            host_sys::log::warn(&format!("title menu: save slot {slot} cannot be loaded: {why}"));
            s.load = None;
        }
    }
}

/// Whether the title shows a save: whether its first button is Continue.
fn has_save() -> bool {
    let Some(places) = layout::places_for(&host_sys::info::build_id()) else { return false };
    let Some(captions) = mem::read_ptr(places.captions_holder, 0).filter(|&c| c != 0) else { return false };
    let at = if mem::read::<u8>(captions, MQ_MODE) == Some(1) { HAS_SAVE_MQ } else { HAS_SAVE };
    mem::read::<u8>(captions, at).is_some_and(|v| v != 0)
}

/// A NUL-terminated string of at most `max` bytes.
fn text(at: u64, max: u64) -> Option<String> {
    let mut out = Vec::new();
    for i in 0..max {
        match mem::read::<u8>(at, i)? {
            0 => return String::from_utf8(out).ok(),
            b => out.push(b),
        }
    }
    None
}

/// The wait node of `req` and its graph's bytes in the game, when it is the title graph's button wait.
fn title_wait(req: u64) -> Option<(u64, u64)> {
    let node = req.checked_sub(WAIT_REQ)?;
    let vtable = Location::title_waitNodeVtable.addr();
    if vtable == 0 || mem::read::<u64>(node, 0) != Some(vtable) {
        return None;
    }
    let file = mem::read_ptr(mem::read_ptr(node, NODE_INST)?, 16)?;
    let base = mem::read_ptr(file, 16)?;
    if mem::read::<u32>(base, 0) != Some(AINB_MAGIC) {
        return None;
    }
    let pool = u64::try_from(mem::read::<i32>(base, AINB_POOL)?).ok()?;
    let at = u64::try_from(mem::read::<i32>(base, AINB_NAME)?).ok()?;
    (text(base + pool + at, 64)? == MODULE).then_some((node, base))
}

/// Where in the loaded graph at `base` the route writes, and the value.
fn route_at(base: u64, route: Route) -> Option<(u64, u32)> {
    let mut bytes = Vec::new();
    for page in 0..GRAPH_PAGES {
        let mut one = [0u8; PAGE];
        if !mem::read_bytes(base, page * PAGE as u64, &mut one) {
            break;
        }
        bytes.extend_from_slice(&one);
    }
    let (at, value) = route(&bytes)?;
    Some((base + at as u64, value))
}

/// Puts back the word a load wrote, now that the graph at `graph` waits again. Only into that same graph: another one
/// means the patched one is gone, and its memory is no longer this module's to write.
fn restore(s: &mut State, graph: u64) {
    if let Some(p) = s.patched.take()
        && p.graph == graph
        && mem::read::<u32>(p.at, 0) == Some(p.new)
    {
        let _ = mem::write::<u32>(p.at, 0, p.old);
    }
}

/// The request's decided name.
fn name_of(req: u64) -> Option<String> {
    let buf = mem::read_ptr(req + REQ_NAME, 0)?;
    let len = mem::read::<u32>(req + REQ_NAME, 8)?.min(63);
    let mut out = vec![0u8; len as usize];
    mem::read_bytes(buf, 0, &mut out).then_some(())?;
    String::from_utf8(out).ok()
}

/// The request's decided name set to `name`: false when it does not fit.
fn set_name(req: u64, name: &str) -> bool {
    let at = req + REQ_NAME;
    let (Some(buf), Some(cap)) = (mem::read_ptr(at, 0), mem::read::<i32>(at, 12)) else { return false };
    if buf == 0 || usize::try_from(cap).map_or(true, |c| c <= name.len()) {
        return false;
    }
    let mut bytes = name.as_bytes().to_vec();
    bytes.push(0);
    mem::write_bytes(buf, 0, &bytes) && mem::write::<u32>(at, 8, name.len() as u32)
}

/// A decided name was written into `req`.
fn decided(req: u64) {
    let Some(owner) = state().owner else { return };
    let Some((node, graph)) = title_wait(req) else { return };
    let part = takeable(req, graph, owner.route);
    let mut s = state();
    match part {
        Some(part) if s.owner.is_some_and(|o| o.key == owner.key) && set_name(req, NOTHING) => {
            take_press(&mut s, Press { node, graph, part });
        }
        // (the game's from here: another button, or a Continue the mod cannot take. What it has not heard is stale)
        _ => expire(&mut s),
    }
}

/// The part pressed, when the button decided is a Continue a mod can answer.
fn takeable(req: u64, graph: u64, route: Route) -> Option<u64> {
    if name_of(req).as_deref() != Some(CONTINUE) || !has_save() {
        return None;
    }
    if route_at(graph, route).is_none() {
        host_sys::log::warn("title menu: this title graph is not one a load can be made on: Continue stays the game's");
        return None;
    }
    mem::read_ptr(req, REQ_PART).filter(|&p| p != 0)
}

/// A Continue taken for the mod: it takes the last one's place for a load, and the mod still hears both.
fn take_press(s: &mut State, press: Press) {
    s.pressed = Some(press);
    s.load = None;
    s.presses = s.presses.saturating_add(1);
}

/// `save.listName` (x20 the request).
fn on_name(cx: &mut SiteCx<'_, '_>) -> i32 {
    decided(cx.guest().x(20));
    cx.next()
}

/// A title button wait, distinct from the same request on the save list.
#[must_use]
pub fn waiting(req: u64) -> bool {
    title_wait(req).is_some()
}

/// Answer the current title wait only after the launcher slot was selected.
/// Obtain Continue from this screen's own list, as no button was pressed.
pub fn answer_selected(g: &mut GuestCtx<'_>, route: Route, slot: u32) -> bool {
    use crate::layout::menus;
    let req = g.x(0);
    let Some((_, graph)) = title_wait(req) else { return false };
    let Some(screen) = mem::read_ptr(req, 16).and_then(|owner| owner.checked_sub(184)) else { return false };
    if !crate::layout::is_class(mem::read::<u64>(screen, 0).unwrap_or(0), menus::title_screen_vtable()) || !has_save() {
        return false;
    }
    let mut part = None;
    crate::menus::each_entry(screen, 64, |button| {
        if button != 0 && menus::PANE_NAME.read(button).and_then(|p| text(p, 64)).as_deref() == Some(CONTINUE) {
            part = Some(button);
        }
    });
    let Some(part) = part else { return false };
    let mut s = state();
    restore(&mut s, graph);
    answer_load(g, &mut s, graph, route, slot, part)
}

/// `save.listBack` (x0 the request): true when the request was answered for a load, with x0 set.
pub fn answer(g: &mut GuestCtx<'_>) -> bool {
    {
        let s = state();
        if s.pressed.is_none() && s.patched.is_none() {
            return false;
        }
    }
    let req = g.x(0);
    let Some((node, graph)) = title_wait(req) else { return false };
    let mut s = state();
    restore(&mut s, graph);
    let Some(press) = s.pressed else { return false };
    if (press.node, press.graph) != (node, graph) {
        // (the title was made again since the press)
        (s.pressed, s.load) = (None, None);
        return false;
    }
    let (Some(load), Some(owner)) = (s.load.filter(|l| l.picked), s.owner) else { return false };
    let slot = load.slot;
    (s.pressed, s.load) = (None, None);
    answer_load(g, &mut s, graph, owner.route, slot, press.part)
}

fn answer_load(g: &mut GuestCtx<'_>, s: &mut State, graph: u64, route: Route, slot: u32, part: u64) -> bool {
    let req = g.x(0);
    if let Some((at, new)) = route_at(graph, route)
        && let Some(old) = mem::read::<u32>(at, 0)
        && mem::write::<u32>(at, 0, new)
    {
        s.patched = Some(Patch { graph, at, old, new });
        if set_name(req, CONTINUE) && mem::write::<u64>(req, REQ_PART, part) {
            host_sys::log::info(&format!("title menu: loading save slot {slot}"));
            g.set_x(0, 1);
            return true;
        }
        restore(s, graph);
    }
    host_sys::log::warn(&format!(
        "title menu: save slot {slot} cannot be loaded: the title's wait could not be answered"
    ));
    false
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    const GRAPH: u64 = 0x8000_0000;

    #[test]
    fn a_pick_does_not_bring_back_a_load_dropped_while_it_ran() {
        let mut s = State { owner: None, presses: 0, pressed: None, load: None, patched: None };
        settle(&mut s, 3, Pick::Picked);
        assert!(s.load.is_none());
        // (nor mark another slot's load, asked meanwhile)
        s.load = Some(Load { slot: 4, picked: false });
        settle(&mut s, 3, Pick::Picked);
        assert!(s.load.is_some_and(|l| l.slot == 4 && !l.picked));
        settle(&mut s, 4, Pick::Picked);
        assert!(s.load.is_some_and(|l| l.picked));
    }

    #[test]
    fn a_press_not_yet_heard_expires_with_the_title() {
        let press = Press { node: GRAPH, graph: GRAPH, part: GRAPH };
        let load = Load { slot: 1, picked: true };
        let mut s = State { owner: None, presses: 1, pressed: Some(press), load: Some(load), patched: None };
        expire(&mut s);
        assert_eq!(s.presses, 0);
        assert!(s.pressed.is_none() && s.load.is_none());
    }

    #[test]
    fn a_second_press_drops_the_first_ones_load_and_both_are_heard() {
        let press = Press { node: GRAPH, graph: GRAPH, part: GRAPH };
        let mut s = State { owner: None, presses: 0, pressed: None, load: None, patched: None };
        take_press(&mut s, press);
        s.load = Some(Load { slot: 1, picked: true });
        take_press(&mut s, press);
        assert_eq!(s.presses, 2);
        assert!(s.pressed.is_some() && s.load.is_none());
    }

    #[test]
    fn a_patched_word_is_put_back_only_into_its_own_graph() {
        fake::reset();
        fake::map(GRAPH, 0x1000);
        let at = GRAPH + 0x40;
        let patch = Patch { graph: GRAPH, at, old: 5, new: 9 };
        let mut s = State { owner: None, presses: 0, pressed: None, load: None, patched: Some(patch) };
        fake::write_u32(at, 9);
        restore(&mut s, GRAPH);
        assert_eq!(mem::read::<u32>(at, 0), Some(5));
        // (another graph waits: the patched one's memory may be anything's now, and is left)
        s.patched = Some(patch);
        fake::write_u32(at, 9);
        restore(&mut s, GRAPH + 0x10_0000);
        assert_eq!(mem::read::<u32>(at, 0), Some(9));
        assert!(s.patched.is_none());
    }
}
