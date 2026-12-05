//! Invincible (the Cheats mod's Debug row, `crate::debug::invincible`): Link takes no hit at all, through the game's
//! own invincibility (docs/dev/reference/actors.md#invincibility).
//!
//! His life component keeps a list of names that hold him invincible with no reaction to a hit
//! (`crate::layout::invincible`). While the row is on, Longshot's name is in it: the game then turns hits away itself,
//! wherever it asks whether he is invincible (seen in the game: no damage and no knockback from Keese). A hit the game
//! marks to land anyway still lands (read from the code). Heart protection is apart: it keeps the hearts of a hit that
//! lands.
//!
//! The name goes in and comes out through the game's own function (`Location::player_lifeInvincible`, as the
//! behaviour node OneShotLifeSetInvincible calls it with IsNoReaction), at Link's update on his own thread
//! (`crate::debug::player_update`). It is put back after a map load (a new Link, a new list). The game's function,
//! asked to take one name out, empties the whole list (and tells his other components it is empty): it takes
//! Longshot's out only when it is the last name. With the game's own names in the list too (a moment of its own
//! invincibility, after a revival fairy, say), Longshot's alone is taken out by hand and the game's stay, in their
//! order; the list stays filled, so his components have nothing new to be told.
//!
//! Each update reads one switch while the row is off and Longshot's name is not in the list; with it on, the list (a
//! few hashes) is read too. The game's function is called only when the name must go in or come out.

use std::sync::atomic::{AtomicU64, Ordering};

use guest::GuestCtx;

use crate::call::{self, Caller, GameCallError};
use crate::layout::actors as actors_layout;
use crate::layout::invincible as layout;
use crate::locations::Location;
use crate::mem;

/// The life component Longshot's name was last put in, 0 none: whether one may need it taken out.
static HELD: AtomicU64 = AtomicU64::new(0);

/// A life component's no-reaction list, as the game reads it.
#[derive(Debug, Clone, PartialEq, Eq)]
struct List {
    /// Its storage.
    names: u64,
    /// How many the storage holds.
    size: i32,
    /// The first name's index in the storage.
    start: i32,
    /// The names, from the first.
    held: Vec<u32>,
}

impl List {
    /// The list at `life`: `None` when it is no list (unreadable, or a size or count the game never makes).
    fn read(life: u64) -> Option<Self> {
        let names = layout::NAMES.read(life)?;
        let size = layout::NAMES_SIZE.read(life)?;
        let start = layout::NAMES_START.read(life)?;
        let count = layout::NAMES_COUNT.read(life)?;
        if count == 0 {
            return Some(List { names, size, start, held: Vec::new() });
        }
        if !(1..=layout::NAMES_MOST).contains(&size) || !(0..=size).contains(&count) || !(0..size).contains(&start) {
            return None;
        }
        let held = (0..count).map(|i| mem::read::<u32>(names, Self::slot(start, size, i))).collect::<Option<_>>()?;
        Some(List { names, size, start, held })
    }

    /// Where the `i`th name from the start is in the storage (bytes).
    fn slot(start: i32, size: i32, i: i32) -> u64 {
        u64::from(((start + i) % size).cast_unsigned()) * 4
    }
}

/// Whether the list at `life` holds `name`, read as the game reads it (a ring from its start); `None` when it is no
/// list (unreadable, or a size or count the game never makes).
#[must_use]
pub fn holds(life: u64, name: u32) -> Option<bool> {
    List::read(life).map(|l| l.held.contains(&name))
}

/// `name` taken out of the list at `life` by hand, the other names kept from the same start in their order and the
/// count lowered: for a list that holds names besides it, which the game's own function would empty. Whether it was.
fn take_out(life: u64, name: u32) -> bool {
    let Some(l) = List::read(life) else { return false };
    let kept: Vec<u32> = l.held.iter().copied().filter(|&n| n != name).collect();
    if kept.len() == l.held.len() {
        return false;
    }
    let Ok(count) = i32::try_from(kept.len()) else { return false };
    (0..count).zip(&kept).all(|(i, &n)| mem::write::<u32>(l.names, List::slot(l.start, l.size, i), n))
        && mem::write::<i32>(life, layout::NAMES_COUNT.offset(), count)
}

/// What Link's update does with Longshot's name in the list.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Step {
    /// Nothing: the list is as the row wants it.
    Keep,
    /// Put the name in.
    Add,
    /// Take it out.
    Remove,
}

/// The step for a list that `has` the name (`None`: no list read) while the row says `on`.
#[must_use]
pub fn step(on: bool, has: Option<bool>) -> Step {
    match (on, has) {
        (true, Some(false)) => Step::Add,
        (false, Some(true)) => Step::Remove,
        _ => Step::Keep,
    }
}

/// The game's own add or removal of `name` (`on`) in the no-reaction list of the life component `life`
/// (OneShotLifeSetInvincible's call with IsNoReaction: the component, on, a pointer to the name's hash, put just below
/// the caller's stack).
pub fn set(caller: &mut impl Caller, life: u64, on: bool, name: u32) -> Result<(), GameCallError> {
    let f = call::func(Location::player_lifeInvincible)?;
    let sp = caller.stack_pointer().and_then(|sp| sp.checked_sub(actors_layout::BELOW_STACK)).map(|a| a & !0xf);
    let Some(arg) = sp.filter(|&a| mem::write::<u32>(a, 0, name)) else {
        return Err(GameCallError::NotInBuild("a stack for the name"));
    };
    caller.call_at(f, arg, &[life, u64::from(on), arg])?;
    Ok(())
}

/// Link's update (`crate::debug::player_update`, on his thread; `components` his): Longshot's name put in his list
/// while the row is on, and taken out once it is off.
pub fn link_update(g: &mut GuestCtx<'_>, components: u64) {
    let on = crate::debug::invincible();
    if !on && HELD.load(Ordering::Relaxed) == 0 {
        return;
    }
    let Some(life) = actors_layout::LIFE_COMPONENT.read_ptr(components).filter(|&l| is_life(l)) else { return };
    match step(on, holds(life, layout::NAME)) {
        Step::Keep => {
            if !on {
                HELD.store(0, Ordering::Relaxed);
            }
        }
        Step::Add => match set(g, life, true, layout::NAME) {
            Ok(()) => HELD.store(life, Ordering::Relaxed),
            Err(e) => said(&format!("cheats: Invincible could not be turned on: {e}")),
        },
        Step::Remove if List::read(life).is_some_and(|l| l.held.len() > 1) => {
            if take_out(life, layout::NAME) {
                HELD.store(0, Ordering::Relaxed);
            } else {
                said("cheats: Invincible could not be turned off: Link's list could not be written");
            }
        }
        Step::Remove => match set(g, life, false, layout::NAME) {
            Ok(()) => HELD.store(0, Ordering::Relaxed),
            Err(e) => said(&format!("cheats: Invincible could not be turned off: {e}")),
        },
    }
}

/// Whether `life` is a life component (its class the one the rules know).
fn is_life(life: u64) -> bool {
    let class = Location::rules_lifeVtable.addr();
    class != 0 && mem::read::<u64>(life, 0) == Some(class)
}

/// A line said once a run.
fn said(line: &str) {
    static SAID: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
    if !SAID.swap(true, Ordering::Relaxed) {
        host_sys::log::warn(line);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::locations::fake as locations;
    use host_sys::call::CallResult;
    use host_sys::fake;
    use std::cell::Cell;
    use std::rc::Rc;

    const COMPONENTS: u64 = 0x9000_0000;
    const LIFE: u64 = 0x9001_0000;
    const NAMES: u64 = 0x9002_0000;
    const STACK: u64 = 0x9003_0000;
    const LIFE_CLASS: u64 = 0x8f00_1000;
    const SET: u64 = 0x8100_0000;
    const SIZE: i32 = 4;

    fn u32_at(addr: u64) -> u32 {
        u32::from_le_bytes(fake::read(addr, 4).try_into().unwrap_or_default())
    }

    fn count() -> i32 {
        u32_at(LIFE + layout::NAMES_COUNT.offset()).cast_signed()
    }

    /// A list of `names` from slot `start` (wrapping), as the game keeps it.
    fn list(start: i32, names: &[u32]) {
        fake::write_u64(LIFE + layout::NAMES.offset(), NAMES);
        fake::write_u32(LIFE + layout::NAMES_SIZE.offset(), SIZE.cast_unsigned());
        fake::write_u32(LIFE + layout::NAMES_START.offset(), start.cast_unsigned());
        fake::write_u32(LIFE + layout::NAMES_COUNT.offset(), u32::try_from(names.len()).unwrap_or(0));
        for (i, &n) in names.iter().enumerate() {
            let at = (start + i32::try_from(i).unwrap_or(0)) % SIZE;
            fake::write_u32(NAMES + u64::from(at.cast_unsigned()) * 4, n);
        }
    }

    /// Link's components, his life component and its list, and the game's function as f_808f75e0 keeps the list: on, a
    /// name not in it is added at its end; off, a name in it empties it. Its calls are counted.
    fn game() -> Rc<Cell<u32>> {
        fake::reset();
        locations::reset();
        fake::map(COMPONENTS, 0x1000);
        fake::map(LIFE, 0x2000);
        fake::map(NAMES, 0x100);
        fake::map(STACK - 0x1000, 0x1000);
        fake::write_u64(COMPONENTS + actors_layout::LIFE_COMPONENT.offset(), LIFE);
        fake::write_u64(LIFE, LIFE_CLASS);
        locations::set(Location::rules_lifeVtable, LIFE_CLASS);
        locations::set(Location::player_lifeInvincible, SET);
        list(0, &[]);
        let calls = Rc::new(Cell::new(0));
        let counted = Rc::clone(&calls);
        fake::add_function(SET, move |a| {
            counted.set(counted.get() + 1);
            assert_eq!(a[0], LIFE, "the life component");
            let name = u32_at(a[2]);
            let has = holds(LIFE, name) == Some(true);
            let (start, n) = (u32_at(LIFE + layout::NAMES_START.offset()).cast_signed(), count());
            if a[1] == 1 && !has {
                fake::write_u32(NAMES + u64::from(((start + n) % SIZE).cast_unsigned()) * 4, name);
                fake::write_u32(LIFE + layout::NAMES_COUNT.offset(), (n + 1).cast_unsigned());
            } else if a[1] == 0 && has {
                fake::write_u64(LIFE + layout::NAMES_START.offset(), 0);
            }
            CallResult::default()
        });
        calls
    }

    fn update() {
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = STACK; // (sp)
        link_update(&mut GuestCtx::new(&mut raw), COMPONENTS);
    }

    #[test]
    fn the_list_is_read_as_the_game_keeps_it() {
        game();
        assert_eq!(holds(LIFE, layout::NAME), Some(false), "empty");
        list(3, &[7, layout::NAME]);
        assert_eq!(holds(LIFE, layout::NAME), Some(true), "after the ring's end, from its start");
        list(1, &[7, 8]);
        assert_eq!(holds(LIFE, layout::NAME), Some(false));
        fake::write_u32(LIFE + layout::NAMES_COUNT.offset(), 9);
        assert_eq!(holds(LIFE, layout::NAME), None, "more than it holds: no list");
        assert_eq!(holds(0x1234_0000, layout::NAME), None, "nothing there");
    }

    #[test]
    fn each_step_only_when_the_list_is_not_as_the_row_wants() {
        assert_eq!(step(true, Some(false)), Step::Add);
        assert_eq!(step(true, Some(true)), Step::Keep);
        assert_eq!(step(false, Some(true)), Step::Remove);
        assert_eq!(step(false, Some(false)), Step::Keep);
        assert_eq!(step(true, None), Step::Keep, "no list read: nothing asked of the game");
    }

    /// (one test sets the row: the switch is the process's)
    #[test]
    fn the_row_puts_longshots_name_in_link_list_once_and_takes_it_out() {
        let calls = game();
        crate::debug::set_invincible(false);
        update();
        assert_eq!(calls.get(), 0, "off: the game is not asked");

        crate::debug::set_invincible(true);
        update();
        assert_eq!((calls.get(), holds(LIFE, layout::NAME)), (1, Some(true)), "on: the game's function put it in");
        update();
        update();
        assert_eq!(calls.get(), 1, "in already: each update only reads the list");

        list(0, &[]); // (a map load: a new Link, a new list)
        update();
        assert_eq!((calls.get(), holds(LIFE, layout::NAME)), (2, Some(true)), "put back");

        crate::debug::set_invincible(false);
        update();
        assert_eq!((calls.get(), holds(LIFE, layout::NAME)), (3, Some(false)), "off: the game's function took it out");
        update();
        assert_eq!(calls.get(), 3, "out: nothing more asked");

        // the game's own names in the list beside Longshot's (its moment of invincibility after a revival fairy, say):
        // turned off, only Longshot's goes, the game's stay in their order, and the game's function, which would empty
        // the list, is not asked
        const GAME: [u32; 2] = [0x1234_5678, 0x9abc_def0];
        crate::debug::set_invincible(true);
        list(3, &[GAME[0]]);
        update();
        assert_eq!(calls.get(), 4);
        fake::write_u32(NAMES + 4, GAME[1]); // (the game adds one more after Longshot's: the ring wraps)
        fake::write_u32(LIFE + layout::NAMES_COUNT.offset(), 3);
        crate::debug::set_invincible(false);
        update();
        let kept = |i: u32| u32_at(NAMES + u64::from((3 + i) % SIZE.cast_unsigned()) * 4);
        assert_eq!((count(), kept(0), kept(1)), (2, GAME[0], GAME[1]), "the game's names kept, in their order");
        assert_eq!((calls.get(), holds(LIFE, layout::NAME)), (4, Some(false)), "Longshot's alone taken out, by hand");
        update();
        assert_eq!(calls.get(), 4);

        fake::write_u64(LIFE, 0x8f00_2000); // (not a life component: nothing is asked of it)
        crate::debug::set_invincible(true);
        update();
        assert_eq!(calls.get(), 4);
        crate::debug::set_invincible(false);
    }
}
