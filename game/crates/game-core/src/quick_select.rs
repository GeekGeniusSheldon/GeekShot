//! Native Quick Select eligibility, assignment and presentation. The game's pouch and pause inventory stay intact.

use std::cell::RefCell;
use std::collections::{BTreeMap, BTreeSet};
use std::sync::{LazyLock, Mutex, MutexGuard};

use game_sites::SiteCx;

use crate::call::{self, Caller, OwnThread};
use crate::layout::items as layout;
use crate::locations::Location;
use crate::{items, mem, player};

const FILTER_SITES: [&str; 3] =
    ["items.quickSelectFilter", "items.quickSelectGroupedFilter", "items.quickSelectKeepHiddenAssignment"];
// The return PCs of the shared builder's calls from Quick Select's query, open and refresh paths.
const WHEEL_CALLERS: [(Location, u64); 4] = [
    (Location::items_shortcutWheelQuery, 0x64),
    (Location::items_shortcutWheelOpen, 0x120),
    (Location::items_shortcutWheelRefresh, 0x25c),
    (Location::items_shortcutWheelSort, 0x60),
];
const NAME_CAPACITY: usize = 64;
const MAX_GROUPS: u32 = 128;
const MAX_NATIVE_ID: i32 = 0x36;
const ITEM_SLOT: u64 = 1;
const BOW: &str = "Weapon_Range_Bow";
const ELEMENTAL_ARROWS: std::ops::Range<i32> = 46..49;

type Hidden = BTreeMap<String, BTreeSet<String>>;
static HIDDEN: LazyLock<Mutex<Hidden>> = LazyLock::new(Default::default);

fn hidden() -> MutexGuard<'static, Hidden> {
    HIDDEN.lock().unwrap_or_else(|error| error.into_inner())
}

/// Whether this build has the native list query and assignment routines.
pub fn selection_available() -> bool {
    [
        Location::items_shortcutGroups,
        Location::items_shortcutEntry,
        Location::items_shortcutName,
        Location::items_shortcutAllowed,
        Location::items_shortcutId,
        Location::items_shortcutCurrent,
        Location::items_shortcutSelect,
    ]
    .into_iter()
    .all(|location| location.func().is_some())
}

/// Whether this build has the hook that hides wheel entries.
pub fn filter_available() -> bool {
    FILTER_SITES.into_iter().all(game_sites::placed)
        && WHEEL_CALLERS.into_iter().all(|(location, _)| location.func().is_some())
}

/// Set an owner's contribution to the union of hidden entries. False means this owner is at its limit.
pub fn set_hidden(owner: &str, item: &str, hide: bool) -> bool {
    let mut hidden = hidden();
    if hide {
        let names = hidden.entry(owner.to_owned()).or_default();
        if names.len() == MAX_GROUPS as usize && !names.contains(item) {
            return false;
        }
        names.insert(item.to_owned());
    } else if let Some(names) = hidden.get_mut(owner) {
        names.remove(item);
        if names.is_empty() {
            hidden.remove(owner);
        }
    }
    true
}

/// Release a stopped mod's wheel exclusions.
pub fn drop_owner(owner: &str) {
    hidden().remove(owner);
}

pub(crate) fn read_name(wrapper: u64, buffer: &mut [u8; NAME_CAPACITY]) -> Option<&str> {
    let ptr = layout::ACTOR_NAME.read_ptr(wrapper)?;
    for offset in 0..NAME_CAPACITY {
        buffer[offset] = mem::read(ptr, offset as u64)?;
        if buffer[offset] == 0 {
            return std::str::from_utf8(&buffer[..offset]).ok();
        }
    }
    None
}

/// Skip the native predicate for a hidden actor when the wheel asks for its list. Other callers use the same builder.
pub(crate) fn filter_entry(site: &mut SiteCx<'_, '_>) -> i32 {
    let g = site.guest();
    // The list builder saves its caller's return address in the standard frame record.
    let Some(return_pc) = layout::FRAME_RETURN_ADDRESS.read(g.x(29)) else { return 0 };
    if !WHEEL_CALLERS
        .into_iter()
        .any(|(location, offset)| location.func().is_some_and(|entry| return_pc == entry.0 + offset))
    {
        return 0;
    }
    if is_hidden_actor(g.x(1)) {
        g.set_w(0, 0);
        return 1;
    }
    0
}

/// The game's opening code resolves the current actor, then assigns its first item if it finds no match.
/// Skip that assignment when the current actor is intentionally hidden. Its unfiltered rebuild would
/// also make the selection indices disagree with the displayed list.
pub(crate) fn keep_hidden_assignment(site: &mut SiteCx<'_, '_>) -> i32 {
    // The opening routine stores the resolved actor's name wrapper at SP + 8, 552 bytes below FP.
    let Some(name) = site.guest().x(29).checked_sub(layout::WHEEL_ACTOR_BELOW_FP) else { return 0 };
    i32::from(is_hidden_actor(name))
}

fn is_hidden_actor(wrapper: u64) -> bool {
    let hidden = hidden();
    if hidden.is_empty() {
        return false;
    }
    let mut buffer = [0; NAME_CAPACITY];
    read_name(wrapper, &mut buffer).is_some_and(|name| hidden.values().any(|names| names.contains(name)))
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) struct Context {
    pub(crate) pouch: u64,
    pub(crate) actor: u64,
    pub(crate) age: u64,
}

pub(crate) fn context() -> Option<Context> {
    if !items::native_play() {
        invalidate_candidates();
        return None;
    }
    let pouch = mem::read_ptr(mem::read_ptr(Location::items_pouch.addr(), 0)?, 0)?;
    let state = mem::read_ptr(mem::read_ptr(Location::items_pouchState.addr(), 0)?, 0)?;
    let age = u64::from(layout::SHORTCUT_AGE.read(state)?);
    (age <= 1).then_some(Context { pouch, actor: player::actor()?, age })
}

fn native_id(caller: &mut OwnThread, pouch: u64, name: u64) -> Option<i32> {
    let id = call::at(caller, Location::items_shortcutId, &[pouch, name]).ok()? as i32;
    (0..=MAX_NATIVE_ID).contains(&id).then_some(id)
}

#[derive(Clone, Copy)]
struct Candidate {
    name: u64,
    category: u64,
    entry: u64,
}

struct CandidateList {
    context: Context,
    list: u64,
    entries: Vec<(String, Candidate)>,
}

thread_local! {
    static CANDIDATES: RefCell<Vec<CandidateList>> = const { RefCell::new(Vec::new()) };
}

/// Start the API's update with a fresh view of native candidate lists.
pub fn invalidate_candidates() {
    CANDIDATES.with_borrow_mut(Vec::clear);
}

fn scan_candidates(context: Context, list: u64) -> Option<CandidateList> {
    let mut caller = OwnThread;
    let groups = call::at(&mut caller, Location::items_shortcutGroups, &[context.pouch, list]).ok()?;
    let len = layout::SHORTCUT_GROUP_COUNT.read(groups)?;
    if len > MAX_GROUPS {
        return None;
    }
    let entries = layout::SHORTCUT_GROUPS.read_ptr(groups)?;
    let entry = Location::items_shortcutEntry.func()?;
    let frame = caller.stack_pointer()?.checked_sub(32)? & !15;
    let mut buffer = [0; NAME_CAPACITY];
    let mut scanned = Vec::with_capacity(len as usize);
    for index in 0..u64::from(len) {
        // The native helper writes its category and variant to two int out parameters on the caller's stack.
        mem::read_ptr(entries, index * 8)?;
        if !mem::write_bytes(frame, 0, &[0; 8]) {
            return None;
        }
        let candidate = caller.call_at(entry, frame, &[context.pouch, list, index, frame, frame + 4]).ok()?;
        if candidate == 0 {
            continue;
        }
        let category = u64::from(mem::read::<u32>(frame, 0)?);
        let name = call::at(&mut caller, Location::items_shortcutName, &[candidate]).ok()?;
        if let Some(actor) = read_name(name, &mut buffer) {
            scanned.push((actor.to_owned(), Candidate { name, category, entry: candidate }));
        }
    }
    Some(CandidateList { context, list, entries: scanned })
}

pub(crate) fn eligible_name(context: Context, actor: &str, list: u64) -> Option<Option<u64>> {
    let matching = |list: &CandidateList| {
        list.entries.iter().filter(|(name, _)| name == actor).map(|(_, entry)| *entry).collect::<Vec<_>>()
    };
    let cached = CANDIDATES.with_borrow(|lists| {
        lists.iter().find(|stored| stored.context == context && stored.list == list).map(matching)
    });
    let candidates = if let Some(cached) = cached {
        cached
    } else {
        let scanned = scan_candidates(context, list)?;
        let result = matching(&scanned);
        CANDIDATES.with_borrow_mut(|lists| {
            lists.retain(|stored| stored.context == context && stored.list != list);
            lists.push(scanned);
        });
        result
    };
    let mut caller = OwnThread;
    for Candidate { name, category, entry } in candidates {
        let allowed = call::at(
            &mut caller,
            Location::items_shortcutAllowed,
            &[context.pouch, name, category, entry, context.age],
        )
        .ok()?;
        if allowed & 1 != 0 {
            return Some(Some(name));
        }
    }
    Some(None)
}

fn entry_id(context: Context, actor: &str) -> Option<Option<i32>> {
    if let Some(name) = eligible_name(context, actor, 0)? {
        return Some(native_id(&mut OwnThread, context.pouch, name));
    }
    // The wheel groups the bow and its arrow types. While an elemental arrow represents that group, the
    // native candidate lookup can omit the plain bow. The bow and ordinary ammunition still belong to Link.
    if actor == BOW
        && ELEMENTAL_ARROWS.contains(&current_id(context)?)
        && items::held(BOW)? > 0
        && items::held("Item_Arrow_Normal")? > 0
    {
        return actor_id(context, actor);
    }
    Some(None)
}

/// Whether the game's Quick Select accepts this actor now, independent of presentation exclusions.
pub fn eligible(actor: &str) -> Option<bool> {
    Some(entry_id(context()?, actor)?.is_some())
}

fn actor_id(context: Context, actor: &str) -> Option<Option<i32>> {
    if actor.len() >= NAME_CAPACITY {
        return Some(None);
    }
    let mut caller = OwnThread;
    let frame = caller.stack_pointer()?.checked_sub(80)? & !15;
    let mut text = [0; 80];
    text[..8].copy_from_slice(&(frame + 8).to_le_bytes());
    text[8..8 + actor.len()].copy_from_slice(actor.as_bytes());
    if !mem::write_bytes(frame, 0, &text) {
        return None;
    }
    let id = caller.call_at(Location::items_shortcutId.func()?, frame, &[context.pouch, frame]).ok()? as i32;
    Some((0..=MAX_NATIVE_ID).contains(&id).then_some(id))
}

fn current_id(context: Context) -> Option<i32> {
    let id =
        call::at(&mut OwnThread, Location::items_shortcutCurrent, &[context.pouch, context.age, ITEM_SLOT]).ok()?;
    Some(id as i32)
}

/// A native quick item slot and any registered custom selection over it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Selection {
    /// The native age index.
    pub age: u64,
    id: i32,
    custom: Option<crate::equipment::CustomShortcut>,
}

/// Read the current selection even when the item is out of ammo or hidden.
pub fn selection() -> Option<Selection> {
    let now = context()?;
    let id = current_id(now)?;
    (-1..=MAX_NATIVE_ID).contains(&id).then(|| Selection {
        age: now.age,
        id,
        custom: crate::equipment::custom_shortcut(),
    })
}

fn assign_id(now: Context, id: i32) -> bool {
    if context() != Some(now) {
        return false;
    }
    let args = [now.pouch, now.age, id as u64, 1, 1];
    let taken = call::at(&mut OwnThread, Location::items_shortcutSelect, &args).is_ok();
    invalidate_candidates();
    taken && current_id(now) == Some(id) && !crate::equipment::custom_selected()
}

/// Restore a prior shortcut through the native assignment operation.
pub fn restore(selection: &Selection) -> bool {
    let Some(now) = context().filter(|now| now.age == selection.age) else { return false };
    if selection.custom.as_ref().is_some_and(|shortcut| !crate::equipment::can_restore_custom(shortcut))
        || !assign_id(now, selection.id)
    {
        return false;
    }
    selection.custom.as_ref().is_none_or(crate::equipment::restore_custom)
        && self::selection().as_ref() == Some(selection)
}

/// Whether this actor is the current native selection, regardless of ammunition or visibility in the wheel.
pub fn selected(actor: &str) -> Option<bool> {
    let context = context()?;
    let Some(id) = actor_id(context, actor)? else { return Some(false) };
    if crate::equipment::custom_selected() {
        return Some(false);
    }
    Some(current_id(context)? == id)
}

/// Select an eligible native item and confirm the result through the same getter as the wheel uses.
pub fn select(actor: &str) -> bool {
    let Some(now) = context() else { return false };
    let Some(Some(id)) = entry_id(now, actor) else { return false };
    assign_id(now, id)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hiding_is_owned_by_each_mod_and_release_restores_its_entries() {
        let name = "Item_DinFire";
        assert!(set_hidden("test/wheel1", name, true));
        assert!(set_hidden("test/wheel2", name, true));
        assert!(set_hidden("test/wheel1", name, false));
        assert!(!hidden().contains_key("test/wheel1"));
        assert!(hidden()["test/wheel2"].contains(name));
        drop_owner("test/wheel2");
        assert!(!hidden().contains_key("test/wheel2"));
    }
}
