//! Hiding a part of an actor's model by its material: the mod API's `actors.setMaterialVisible` and
//! `actors.materials`. What was read of the game and how sure it is: docs/dev/reference/actors.md#hiding-a-part-of-a-model;
//! the layout: [`crate::layout::materials`].
//!
//! **What it hides.** A model's shapes are drawn one per material, so a material is the part a mod names
//! (`Longshot.exe mod shapes` lists a model's). Each unit of the model keeps a bit a material, shown or not, and its
//! own setter (`actors.materialSetVisible`) changes one: the game's own way of hiding a part, the one its gear uses
//! (a tunic hides the green one's materials). The bit is the model's, not a view's, so the part is very likely gone
//! from every view the model is drawn in, its shadow too (not yet seen in a scene with the sun's shadow).
//!
//! **Where it runs.** Nothing is written from the main thread. The main thread keeps each hidden material (the
//! actor, and each unit of its model with a material of that name, with the material's index) and publishes them as
//! one table, `actors.materials`, when it changes; the inline site `actors.material`, at the entry of the actor's
//! frame, makes them on the thread about to update it, through the unit's own setter ([`site_materials`]). With
//! nothing hidden and nothing being given back no table is published, and each site is one relaxed load.
//!
//! **Held, and given back.** A hidden material stays hidden while it is asked for. The game's own changes to it are
//! seen at the setter itself (the site `actors.materialSet`, [`site_set`]): while it is held, the game's show is noted
//! and the material kept hidden, and the game's hide noted too, so the game's state is always its latest. Let go, it is
//! given back as the game last asked: shown when the game showed it, left hidden when the game hid it (a tunic put on
//! while it was held). A release is kept until the actor's own update has made it, however long the actor waits (out of
//! range, frozen), and ends unmade only when the actor, or the unit, is gone.
//!
//! **The model's units.** A model may be made again, and its units with it. They are matched each frame one by one
//! (the unit and its model resource): a unit that stays keeps what was seen of it, a new one with a material of that
//! name takes the hide, and a hide that finds no unit for a while waits for them.

use std::cell::Cell;
use std::sync::Arc;
use std::sync::atomic::{AtomicU8, AtomicU32, Ordering};

use game_sites::{MainCell, MainThread};
use guest::GuestCtx;

use crate::actors::{has_actor_vtable, is_game_actor, ptr, publish_rule};
use crate::call;
use crate::layout::actors as actor_layout;
use crate::layout::materials as layout;
use crate::layout::pose as model_layout;
use crate::locations::Location;
use crate::mem;

/// Materials hidden at once, every mod's together.
pub const HIDDEN_MAX: usize = 256;
/// A material's name holds 1 to this many bytes less one (printable ASCII, no space).
pub const NAME_MAX: usize = 64;
/// Frames a unit away from its actor's model is waited for, each its own, once the model has units again without it:
/// then it is let go of. An actor's model gets its units at its part's set-up and changes next when the part tears it
/// down and makes it again (f_83b36330, f_83b391d0 in build e0f3ccfa; no entry was found taken out in one call and put
/// back in a later one), so a unit away while the model has others is one of a model made again, or one the set-up's
/// grouping took out for good: see docs/dev/reference/actors.md.
pub const AWAY_FRAMES: u32 = 60;
const TABLE: &str = "actors.materials";

/// Whether this build hides materials (`game_materials_features`): its layout (checked on both builds), the site, and
/// the setter. Any thread.
#[must_use]
pub fn features() -> bool {
    crate::layout::holds_for(&host_sys::info::build_id())
        && game_sites::placed("actors.material")
        && Location::actors_materialSetVisible.func().is_some()
}

/// Whether a material's name is one the API takes: 1 to 63 bytes of printable ASCII, no space.
#[must_use]
pub fn name_ok(s: &str) -> bool {
    !s.is_empty() && s.len() < NAME_MAX && s.bytes().all(|b| (0x21..=0x7e).contains(&b))
}

// ---- what the main thread and the site share ----

/// The game's own state of a hidden material: not yet seen.
const GAME_UNKNOWN: u8 = 0;
/// ... the game last showed it.
const GAME_SHOWN: u8 = 1;
/// ... the game last hid it.
const GAME_HIDDEN: u8 = 2;

/// One hidden material of one unit, shared between the main thread and the game's threads across tables.
#[derive(Debug, Default)]
pub struct Shared {
    /// The game's own state ([`GAME_UNKNOWN`], [`GAME_SHOWN`], [`GAME_HIDDEN`]): what its setter last asked
    /// ([`site_set`]), or the bit as the site first found it.
    game: AtomicU8,
    /// The newest [`MaterialEntry::generation`] the site has made (a hide or a release; a site still reading an older
    /// table cannot acknowledge a newer intent).
    made: AtomicU32,
}

/// One entry of the table the sites read.
#[derive(Debug, Clone)]
pub struct MaterialEntry {
    /// The actor.
    pub actor: u64,
    /// Its components when the material was found.
    pub components: u64,
    /// The unit of its model.
    pub unit: u64,
    /// The unit's model resource when it was matched: a unit made again at that address for another model is not this
    /// entry's.
    pub resource: u64,
    /// The material's index in the unit's model.
    pub index: u16,
    /// Hidden (held), or given back.
    pub hide: bool,
    /// The main thread's intent's number: each hide and release of the material a new one.
    pub generation: u32,
    shared: Arc<Shared>,
}

impl PartialEq for MaterialEntry {
    fn eq(&self, o: &Self) -> bool {
        self.actor == o.actor
            && self.components == o.components
            && self.unit == o.unit
            && self.resource == o.resource
            && self.index == o.index
            && self.hide == o.hide
            && self.generation == o.generation
            && Arc::ptr_eq(&self.shared, &o.shared)
    }
}

/// The table the sites `actors.material` and `actors.materialSet` read: its entries sorted by actor.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct MaterialTable {
    /// Sorted by actor.
    pub e: Vec<MaterialEntry>,
}

// ---- the game's memory ----

/// The units of the actor's model whose class has the material setter.
fn units(actor: u64) -> Vec<u64> {
    let setter = Location::actors_materialSetVisible.addr();
    let Some(model) = ptr(actor, actor_layout::COMPONENTS)
        .and_then(|c| ptr(c, model_layout::COMPONENTS_MODEL))
        .and_then(|c| ptr(c, model_layout::MODEL_OBJECT))
    else {
        return Vec::new();
    };
    let (Some(count), Some(entries)) = (layout::MODEL_UNIT_COUNT.read(model), ptr(model, layout::MODEL_UNITS)) else {
        return Vec::new();
    };
    if setter == 0 || count > layout::UNITS_MAX {
        return Vec::new();
    }
    (0..u64::from(count))
        .filter_map(|k| crate::actors::ptr_at(entries, 8 * k))
        .filter_map(|e| ptr(e, layout::ENTRY_UNIT))
        .filter(|&u| has_setter(u, setter))
        .collect()
}

/// Whether the unit's class has the material setter `setter` in its slot.
fn has_setter(unit: u64, setter: u64) -> bool {
    ptr(unit, layout::UNIT_VTABLE).and_then(|v| ptr(v, layout::VTABLE_MATERIAL_SET)) == Some(setter)
}

/// A unit's model resource (FMDL) and its material count.
fn resource(unit: u64) -> Option<(u64, u16)> {
    let res = ptr(ptr(ptr(unit, layout::UNIT_OWNER)?, layout::OWNER_RESOURCE)?, layout::RESOURCE_MODEL)?;
    if layout::FMDL_MAGIC.read(res) != Some(layout::FMDL) {
        return None;
    }
    let n = layout::FMDL_MATERIAL_COUNT.read(res).filter(|&n| n <= layout::MATERIALS_MAX)?;
    Some((res, n))
}

/// A unit's materials' names, in its model's order ("" for one unreadable, a record past the end of the address space
/// among them).
fn names(unit: u64) -> Vec<String> {
    let Some((res, n)) = resource(unit) else { return Vec::new() };
    let Some(records) = ptr(res, layout::FMDL_MATERIALS) else { return Vec::new() };
    (0..u64::from(n))
        .map(|i| {
            i.checked_mul(layout::MATERIAL_SIZE)
                .and_then(|o| records.checked_add(o))
                .and_then(material_name)
                .unwrap_or_default()
        })
        .collect()
}

/// A material record's name: a pointer to its length (u16) and its bytes.
fn material_name(record: u64) -> Option<String> {
    if layout::FMAT_MAGIC.read(record) != Some(layout::FMAT) {
        return None;
    }
    let at = mem::read_ptr(record, layout::MATERIAL_NAME.offset())?;
    let len = usize::from(mem::read::<u16>(at, 0)?);
    let mut b = [0u8; NAME_MAX];
    if !(1..NAME_MAX).contains(&len) || !mem::read_bytes(at, 2, &mut b[..len]) {
        return None;
    }
    let s = String::from_utf8_lossy(&b[..len]).into_owned();
    name_ok(&s).then_some(s)
}

/// A unit's material shown now, `None` when its bits cannot be read.
fn shown(unit: u64, index: u16) -> Option<bool> {
    let bits = ptr(unit, layout::UNIT_MATERIAL_BITS)?;
    let word = mem::read::<u32>(bits, 4 * u64::from(index / 32))?;
    Some(word >> (index % 32) & 1 == 1)
}

/// Whether `unit` still reads as a unit with the setter and the model resource `res`.
fn is_unit_of(unit: u64, res: u64) -> bool {
    let setter = Location::actors_materialSetVisible.addr();
    setter != 0 && has_setter(unit, setter) && resource(unit).is_some_and(|(r, _)| r == res)
}

/// The indices of the unit's materials named `name`.
fn indices(unit: u64, name: &str) -> Vec<u16> {
    names(unit).iter().enumerate().filter(|(_, n)| *n == name).filter_map(|(i, _)| u16::try_from(i).ok()).collect()
}

/// Each (unit, index) of the actor's model whose material is named `name`.
#[cfg(test)]
fn find(actor: u64, name: &str) -> Vec<(u64, u16)> {
    units(actor).into_iter().flat_map(|u| indices(u, name).into_iter().map(move |i| (u, i))).collect()
}

// ---- the game's job threads ----

thread_local! {
    /// The unit and index of the site's own call of the setter while it runs on this thread: [`site_set`] lets that one
    /// call through as it is (any other, one the game might make from inside it, is the game's).
    static OURS: Cell<Option<(u64, u32)>> = const { Cell::new(None) };
}

/// The site `actors.material`'s work (`hos_actor_materials`, the inline C's call): the materials of the table for
/// `actor` hidden, or given back, by the unit's own setter, on the thread about to update the actor.
pub fn site_materials(g: &mut GuestCtx<'_>, table: &MaterialTable, actor: u64) {
    site_with(table, actor, |unit, index, show| {
        OURS.with(|o| o.set(Some((unit, u32::from(index)))));
        let made = call::actors::material_set_visible(g, unit, index, show).is_ok();
        OURS.with(|o| o.set(None));
        made
    });
}

/// The site's work with `set` the setter's call (a test's stand-in).
fn site_with(table: &MaterialTable, actor: u64, mut set: impl FnMut(u64, u16, bool) -> bool) {
    let entries = &table.e;
    let lo = entries.partition_point(|e| e.actor < actor);
    let mine = &entries[lo..entries[lo..].partition_point(|e| e.actor == actor) + lo];
    // (still the actor it was found in; its model's units now, each with the setter and the entry's resource: a unit of
    // a model made again this frame, before the main thread finds the new ones, is no longer among them, or is another
    // model's at the same address, and is never called)
    if mine.is_empty() || !has_actor_vtable(actor) {
        return;
    }
    let live = units(actor);
    for e in mine {
        if ptr(actor, actor_layout::COMPONENTS) != Some(e.components)
            || !live.contains(&e.unit)
            || !is_unit_of(e.unit, e.resource)
        {
            continue;
        }
        let Some(now) = shown(e.unit, e.index) else { continue };
        let game = &e.shared.game;
        let made = if e.hide {
            if now {
                // (shown: as the game had it when first seen, or shown again by a way the setter's site did not see)
                game.store(GAME_SHOWN, Ordering::Relaxed);
                set(e.unit, e.index, false)
            } else {
                let _ = game.compare_exchange(GAME_UNKNOWN, GAME_HIDDEN, Ordering::Relaxed, Ordering::Relaxed);
                true
            }
        } else {
            // (given back as the game last asked; never seen: never changed)
            match game.load(Ordering::Relaxed) {
                GAME_SHOWN if !now => set(e.unit, e.index, true),
                GAME_HIDDEN if now => set(e.unit, e.index, false),
                _ => true,
            }
        };
        if made {
            e.shared.made.fetch_max(e.generation, Ordering::Release);
        }
    }
}

/// The site `actors.materialSet`'s work (`hos_material_set`): the game's own setter about to set the unit's material
/// `index` to `shown`. A material of the table has the game's state noted, and one held hidden stays hidden: the value
/// the setter sets. The site's own call ([`site_materials`]) goes through as it is. An entry is left out unless its
/// actor still has the components it was found in and the unit is still one of its model's, of the entry's resource
/// (the table is up to a frame old: the unit may be another model's now). Any thread.
#[must_use]
pub fn site_set(table: &MaterialTable, unit: u64, index: u32, shown: bool) -> bool {
    if OURS.with(Cell::get) == Some((unit, index)) {
        return shown;
    }
    let mut out = shown;
    for e in table.e.iter().filter(|e| e.unit == unit && u32::from(e.index) == index) {
        if ptr(e.actor, actor_layout::COMPONENTS) != Some(e.components)
            || !is_unit_of(unit, e.resource)
            || !units(e.actor).contains(&unit)
        {
            continue;
        }
        e.shared.game.store(if shown { GAME_SHOWN } else { GAME_HIDDEN }, Ordering::Relaxed);
        if e.hide {
            out = false;
        }
    }
    out
}

// ---- the main thread's side ----

/// One unit of a hidden material's actor's model, at one material of that name.
struct At {
    unit: u64,
    /// The unit's model resource when it was matched (a unit made again for another model is another unit).
    resource: u64,
    index: u16,
    shared: Arc<Shared>,
}

/// One unit of a hidden material's actor's model, looked at for the material's name.
struct Looked {
    unit: u64,
    /// The unit's model resource when it was looked at.
    resource: u64,
    /// Frames it has been away from the model while the model has had other units ([`AWAY_FRAMES`]).
    away: u32,
}

/// One material of one actor, held hidden or being given back.
struct Hidden {
    actor: u64,
    components: u64,
    name: String,
    /// Held hidden (else being given back, until the site has made it in each unit).
    held: bool,
    /// The intent's number ([`MaterialEntry::generation`]): each hide and release a new one.
    generation: u32,
    /// Where it is hidden: each unit's material of that name.
    at: Vec<At>,
    /// The units looked at for the name (one with no such material is not read again while it stays); each unit of
    /// `at` is one of them.
    looked: Vec<Looked>,
}

impl Hidden {
    /// The model's units matched one by one, by the unit and its resource: one that stays keeps what was seen of it;
    /// one away (not in the model now: a model being made again) keeps it too, waiting for it to come back while the
    /// model has no readable units (its count held), and for [`AWAY_FRAMES`] frames of its own (`frame`: once a frame)
    /// once it has others; one still in the model whose resource cannot be read as a model for now is a gap too (its
    /// count held, until it reads again or leaves the list); one away longer, whose address is back for another
    /// resource, or that no longer reads as that unit, is let go of with it; a new one is looked at for the name,
    /// taking the hide while it is held.
    fn reconcile(&mut self, frame: bool) {
        let listed = units(self.actor);
        let now: Vec<(u64, u64)> = listed.iter().filter_map(|&u| resource(u).map(|(r, _)| (u, r))).collect();
        self.looked.retain_mut(|l| {
            if now.contains(&(l.unit, l.resource)) {
                l.away = 0;
                return true;
            }
            // (still in the model's list, its resource not readable as a model for now: a gap too, its count held)
            if listed.contains(&l.unit) && resource(l.unit).is_none() {
                return true;
            }
            if now.iter().any(|&(u, _)| u == l.unit) || !is_unit_of(l.unit, l.resource) {
                return false;
            }
            // (no units: a gap, waited out with the count held, so a model made again with an empty frame each time
            // still lets an old unit go)
            if now.is_empty() {
                return true;
            }
            if frame {
                l.away = l.away.saturating_add(1);
            }
            l.away <= AWAY_FRAMES
        });
        let looked = &self.looked;
        self.at.retain(|a| looked.iter().any(|l| (l.unit, l.resource) == (a.unit, a.resource)));
        if !self.held {
            return;
        }
        for &(unit, resource) in &now {
            if self.looked.iter().any(|l| (l.unit, l.resource) == (unit, resource)) {
                continue;
            }
            self.looked.push(Looked { unit, resource, away: 0 });
            for index in indices(unit, &self.name) {
                self.at.push(At { unit, resource, index, shared: Arc::new(Shared::default()) });
            }
        }
    }

    /// Let go: given back at the actor's next update.
    fn release(&mut self) {
        if self.held {
            self.held = false;
            // (a new intent: an acknowledgement of the hide is not one of it)
            self.generation = self.generation.saturating_add(1);
        }
    }
}

/// The main thread's own: every hidden material.
pub(crate) struct Hider {
    hidden: Vec<Hidden>,
    table: Option<MaterialTable>,
}

impl Hider {
    pub(crate) const fn new() -> Self {
        Self { hidden: Vec::new(), table: None }
    }

    /// Hides the material (held until shown again), or shows it again: see [`set_visible`].
    pub(crate) fn set_visible(&mut self, actor: u64, name: &str, visible: bool) -> bool {
        if !name_ok(name) {
            return false;
        }
        let i = self.hidden.iter().position(|h| h.actor == actor && h.name == name);
        if visible {
            if let Some(i) = i {
                self.hidden[i].release();
            }
            return true;
        }
        if !features() || !is_game_actor(actor) {
            return false;
        }
        let Some(components) = ptr(actor, actor_layout::COMPONENTS) else { return false };
        if let Some(i) = i {
            let h = &mut self.hidden[i];
            if h.components != components {
                h.components = components;
                h.at.clear();
                h.looked.clear();
            }
            if !h.held {
                h.held = true;
                h.generation = h.generation.saturating_add(1);
                // (the units given back already are looked at again: they take the hide again)
                let at = &h.at;
                h.looked.retain(|l| at.iter().any(|a| (a.unit, a.resource) == (l.unit, l.resource)));
            }
            h.reconcile(false);
            return true;
        }
        if self.hidden.len() >= HIDDEN_MAX {
            return false;
        }
        let mut h = Hidden {
            actor,
            components,
            name: name.to_owned(),
            held: true,
            generation: 1,
            at: Vec::new(),
            looked: Vec::new(),
        };
        h.reconcile(false);
        if h.at.is_empty() {
            return false;
        }
        self.hidden.push(h);
        true
    }

    /// Every hide of the actor let go: see [`let_go`].
    pub(crate) fn let_go(&mut self, actor: u64) {
        for h in self.hidden.iter_mut().filter(|h| h.actor == actor) {
            h.release();
        }
    }

    /// Once a frame: see [`frame`]. `publish` puts the table up (`None`: takes it back) and says whether it did.
    pub(crate) fn frame(&mut self, publish: &mut dyn FnMut(Option<Box<MaterialTable>>) -> bool) {
        self.hidden.retain_mut(|h| {
            // (the actor gone, or made again: its model, and every bit of it, with it; components unreadable for now
            // are a gap, waited out)
            if !is_game_actor(h.actor) || ptr(h.actor, actor_layout::COMPONENTS).is_some_and(|c| c != h.components) {
                return false;
            }
            h.reconcile(true);
            if h.held {
                return true;
            }
            let g = h.generation;
            h.at.retain(|a| a.shared.made.load(Ordering::Acquire) < g);
            !h.at.is_empty()
        });
        let mut next = MaterialTable::default();
        for h in &self.hidden {
            for a in &h.at {
                next.e.push(MaterialEntry {
                    actor: h.actor,
                    components: h.components,
                    unit: a.unit,
                    resource: a.resource,
                    index: a.index,
                    hide: h.held,
                    generation: h.generation,
                    shared: Arc::clone(&a.shared),
                });
            }
        }
        next.e.sort_by_key(|e| e.actor);
        if next.e.is_empty() {
            if self.table.is_some() && publish(None) {
                self.table = None;
            }
            return;
        }
        if self.table.as_ref() == Some(&next) {
            return;
        }
        if publish(Some(Box::new(next.clone()))) {
            self.table = Some(next);
        }
    }

    /// The actor's materials and whether each is shown now: shown when any unit with that name shows it.
    fn materials(actor: u64) -> Option<Vec<MaterialState>> {
        if !features() || !is_game_actor(actor) {
            return None;
        }
        let units = units(actor);
        if units.is_empty() {
            return None;
        }
        let mut out: Vec<MaterialState> = Vec::new();
        for u in units {
            for (i, name) in names(u).into_iter().enumerate() {
                let Ok(index) = u16::try_from(i) else { break };
                if name.is_empty() {
                    continue;
                }
                let shown = shown(u, index).unwrap_or(true);
                match out.iter_mut().find(|m| m.name == name) {
                    Some(m) => m.shown |= shown,
                    None => out.push(MaterialState { name, shown }),
                }
            }
        }
        Some(out)
    }
}

/// One material of an actor's model, as [`materials`] reads it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MaterialState {
    /// Its name.
    pub name: String,
    /// Shown now (by the game and the mods together), in any unit of the model with a material of that name.
    pub shown: bool,
}

static HIDER: MainCell<Hider> = MainCell::new(Hider::new());

/// Hides the actor's material `name` from its next frame, held until it is shown again, or shows it again: given back
/// as the game last asked (`game_materials_set_visible`). Every unit of the actor's model with a material of that name
/// takes it, a unit the model gains while it is held too. False when this build cannot, the actor is no GameActor or
/// its model has no such material, or [`HIDDEN_MAX`] materials are hidden or being given back; showing one not hidden
/// is true, and so is hiding one held already.
pub fn set_visible(main: &MainThread, actor: u64, name: &str, visible: bool) -> bool {
    HIDER.borrow(main).set_visible(actor, name, visible)
}

/// The actor's model's materials, each once, in its order, and whether each is shown now, in any unit
/// (`game_materials_list`); `None` when this build cannot read them or the actor has no model whose units it knows.
#[must_use]
pub fn materials(_main: &MainThread, actor: u64) -> Option<Vec<MaterialState>> {
    Hider::materials(actor)
}

/// Every hide of the actor let go (the actors' list no longer has it: `game_materials_let_go`): each given back at the
/// actor's next update, should it come back, and dropped unmade only when the actor is gone or made again, or the unit
/// is no longer that unit.
pub fn let_go(main: &MainThread, actor: u64) {
    HIDER.borrow(main).let_go(actor);
}

/// Once a frame, after everything the mods asked this frame (`game_materials_frame`): the hidden materials and those
/// being given back published for the game's threads, only when they changed, taken back when none is left. One load
/// with nothing hidden.
pub fn frame(main: &MainThread) {
    let mut h = HIDER.borrow(main);
    if h.hidden.is_empty() && h.table.is_none() {
        return;
    }
    h.frame(&mut |t| publish_rule(TABLE, t));
}

/// Nothing hidden, for a fake game's new world (the feature `fake`).
#[cfg(feature = "fake")]
pub fn fake_reset(main: &MainThread) {
    *HIDER.borrow(main) = Hider::new();
}

/// The site `actors.material` as a fake game reaches it (the feature `fake`): the setter is the fake game's own (`set`:
/// the unit, the index, shown), the site's own calls.
#[cfg(feature = "fake")]
pub fn fake_site(actor: u64, set: &mut dyn FnMut(u64, u16, bool) -> bool) {
    let Some(id) = game_sites::TableId::by_name(TABLE) else { return };
    game_sites::rules::with_published::<MaterialTable, _>(id, |t| {
        if let Some(t) = t {
            site_with(t, actor, &mut *set);
        }
    });
}

/// The site `actors.materialSet` as a fake game reaches it (the feature `fake`): the game's own setter about to set the
/// unit's material; the value it sets.
#[cfg(feature = "fake")]
#[must_use]
pub fn fake_set(unit: u64, index: u16, shown: bool) -> bool {
    let Some(id) = game_sites::TableId::by_name(TABLE) else { return shown };
    game_sites::rules::with_published::<MaterialTable, _>(id, |t| {
        t.map_or(shown, |t| site_set(t, unit, u32::from(index), shown))
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::actors::testing::*;
    use crate::locations::fake as locations;
    use host_sys::fake;

    const SETTER: u64 = 0x8e50_0000;
    const UNIT_VTABLE: u64 = 0x8f50_0000;

    /// The made-up model's unit of the `k`-th actor.
    fn unit(k: u64) -> u64 {
        MISC + 0x4_0000 + k * 0x1000
    }

    /// The `k`-th actor given a model of one unit with these materials, all shown.
    fn put_model(k: u64, materials: &[&str]) {
        let base = MISC + 0x5_0000 + k * 0x1000;
        let (part, model, entries, entry, owner, holder, res, records, bits, names) = (
            base,
            base + 0x100,
            base + 0x200,
            base + 0x240,
            base + 0x280,
            base + 0x300,
            base + 0x380,
            base + 0x400,
            base + 0x3c0,
            base + 0xc00,
        );
        let u = unit(k);
        fake::write_u64(components(k) + model_layout::COMPONENTS_MODEL.offset(), part);
        fake::write_u64(part + model_layout::MODEL_OBJECT.offset(), model);
        fake::write_u32(model + layout::MODEL_UNIT_COUNT.offset(), 1);
        fake::write_u64(model + layout::MODEL_UNITS.offset(), entries);
        fake::write_u64(entries, entry);
        fake::write_u64(entry + layout::ENTRY_UNIT.offset(), u);
        fake::write_u64(u + layout::UNIT_VTABLE.offset(), UNIT_VTABLE);
        fake::write_u64(u + layout::UNIT_MATERIAL_BITS.offset(), bits);
        fake::write_u32(bits, u32::MAX);
        fake::write_u64(u + layout::UNIT_OWNER.offset(), owner);
        fake::write_u64(owner + layout::OWNER_RESOURCE.offset(), holder);
        fake::write_u64(holder + layout::RESOURCE_MODEL.offset(), res);
        fake::write(res, b"FMDL");
        fake::write_u64(res + layout::FMDL_MATERIALS.offset(), records);
        fake::write(res + layout::FMDL_MATERIAL_COUNT.offset(), &(materials.len() as u16).to_le_bytes());
        for (i, m) in materials.iter().enumerate() {
            let r = records + layout::MATERIAL_SIZE * i as u64;
            let text = names + 0x40 * i as u64;
            fake::write(r, b"FMAT");
            fake::write_u64(r + layout::MATERIAL_NAME.offset(), text);
            fake::write(text, &(m.len() as u16).to_le_bytes());
            fake::write(text + 2, m.as_bytes());
        }
    }

    /// The `k`-th actor's model's second unit (of the same model resource, its own bits).
    fn unit2(k: u64) -> u64 {
        unit(k) + 0x800
    }

    /// The `k`-th actor's model given its second unit, all its materials shown: the model's units `[unit, unit2]`.
    fn put_unit2(k: u64) {
        let base = MISC + 0x5_0000 + k * 0x1000;
        let (model, entries, entry2) = (base + 0x100, base + 0x200, base + 0x250);
        let (u, u2) = (unit(k), unit2(k));
        fake::write_u64(entries + 8, entry2);
        fake::write_u64(entry2 + layout::ENTRY_UNIT.offset(), u2);
        fake::write_u64(u2 + layout::UNIT_VTABLE.offset(), UNIT_VTABLE);
        fake::write_u64(u2 + layout::UNIT_MATERIAL_BITS.offset(), u2 + 0x100);
        fake::write_u32(u2 + 0x100, u32::MAX);
        fake::write_u64(u2 + layout::UNIT_OWNER.offset(), ptr(u, layout::UNIT_OWNER).unwrap());
        fake::write_u32(model + layout::MODEL_UNIT_COUNT.offset(), 2);
    }

    /// The `k`-th actor's model's units now: `units` of its two (`[unit]`, `[unit2]`, both, or none).
    fn set_units(k: u64, units: &[u64]) {
        let base = MISC + 0x5_0000 + k * 0x1000;
        let (model, entries) = (base + 0x100, base + 0x200);
        for (i, u) in units.iter().enumerate() {
            let entry = base + 0x240 + 0x10 * i as u64;
            fake::write_u64(entries + 8 * i as u64, entry);
            fake::write_u64(entry + layout::ENTRY_UNIT.offset(), *u);
        }
        fake::write_u32(model + layout::MODEL_UNIT_COUNT.offset(), units.len() as u32);
    }

    /// The `k`-th actor's unit made again at its address for another model resource with these materials, all shown.
    fn remake_unit(k: u64, materials: &[&str]) {
        let base = MISC + 0x7_0000 + k * 0x1000;
        let (owner, holder, res, records, names) = (base, base + 0x80, base + 0x100, base + 0x200, base + 0x800);
        let u = unit(k);
        fake::write_u64(u + layout::UNIT_OWNER.offset(), owner);
        fake::write_u64(owner + layout::OWNER_RESOURCE.offset(), holder);
        fake::write_u64(holder + layout::RESOURCE_MODEL.offset(), res);
        fake::write(res, b"FMDL");
        fake::write_u64(res + layout::FMDL_MATERIALS.offset(), records);
        fake::write(res + layout::FMDL_MATERIAL_COUNT.offset(), &(materials.len() as u16).to_le_bytes());
        for (i, m) in materials.iter().enumerate() {
            let r = records + layout::MATERIAL_SIZE * i as u64;
            let text = names + 0x40 * i as u64;
            fake::write(r, b"FMAT");
            fake::write_u64(r + layout::MATERIAL_NAME.offset(), text);
            fake::write(text, &(m.len() as u16).to_le_bytes());
            fake::write(text + 2, m.as_bytes());
        }
        fake::write_u32(ptr(u, layout::UNIT_MATERIAL_BITS).unwrap(), u32::MAX);
    }

    /// A unit made at `u` like the `k`-th actor's (its class and model resource), all its materials shown.
    fn copy_unit(k: u64, u: u64) {
        fake::write_u64(u + layout::UNIT_VTABLE.offset(), UNIT_VTABLE);
        fake::write_u64(u + layout::UNIT_MATERIAL_BITS.offset(), u + 0x100);
        fake::write_u32(u + 0x100, u32::MAX);
        fake::write_u64(u + layout::UNIT_OWNER.offset(), ptr(unit(k), layout::UNIT_OWNER).unwrap());
    }

    /// A unit's bits as the game keeps them.
    fn bits_of(u: u64) -> u32 {
        let b = ptr(u, layout::UNIT_MATERIAL_BITS).unwrap();
        u32::from_le_bytes(fake::read(b, 4).try_into().unwrap())
    }

    /// The `k`-th actor's unit's bits.
    fn bits(k: u64) -> u32 {
        bits_of(unit(k))
    }

    /// One bit of a unit set or cleared, as its setter does.
    fn set_bit(u: u64, index: u16, shown: bool) {
        let b = ptr(u, layout::UNIT_MATERIAL_BITS).unwrap();
        let w = bits_of(u);
        let w = if shown { w | 1 << index } else { w & !(1 << index) };
        fake::write_u32(b, w);
    }

    /// The game's own setter, unhooked: one bit set or cleared.
    fn game_set(k: u64, index: u16, shown: bool) {
        set_bit(unit(k), index, shown);
    }

    /// The game's own setter through the site `actors.materialSet` and the table published now: the value set.
    fn game_set_hooked(h: &Hider, u: u64, index: u16, shown: bool) -> bool {
        let v = h.table.as_ref().map_or(shown, |t| site_set(t, u, u32::from(index), shown));
        set_bit(u, index, v);
        v
    }

    fn materials_world() {
        world();
        fake::set_build("test", layout::BUILD);
        locations::set(Location::actors_materialSetVisible, SETTER);
        fake::add_function(SETTER, |_| host_sys::call::CallResult::default());
        fake::map(UNIT_VTABLE, 0x1000);
        fake::write_u64(UNIT_VTABLE + layout::VTABLE_MATERIAL_SET.offset(), SETTER);
        put_actor(0, 100);
        put_model(0, &["Mt_Body", "Mt_Hair", "Mt_Face"]);
    }

    /// The actor's update with this table (the site, with the game's setter). How many sets.
    fn update_with(t: &MaterialTable) -> usize {
        let mut sets = 0;
        site_with(t, actor(0), |u, i, s| {
            sets += 1;
            set_bit(u, i, s);
            true
        });
        sets
    }

    /// A frame: the table published, then the actor's update. How many sets.
    fn frame_of(h: &mut Hider) -> usize {
        h.frame(&mut |_| true);
        h.table.clone().map_or(0, |t| update_with(&t))
    }

    /// A frame with no update of the actor (out of range, frozen): the table published only.
    fn frame_without_update(h: &mut Hider) {
        h.frame(&mut |_| true);
    }

    #[test]
    fn a_material_is_found_by_name_and_read() {
        materials_world();
        assert_eq!(find(actor(0), "Mt_Hair"), [(unit(0), 1)]);
        assert!(find(actor(0), "Mt_None").is_empty());
        let all = Hider::materials(actor(0)).unwrap();
        assert_eq!(all.iter().map(|m| m.name.as_str()).collect::<Vec<_>>(), ["Mt_Body", "Mt_Hair", "Mt_Face"]);
        assert!(all.iter().all(|m| m.shown));
    }

    #[test]
    fn a_hidden_material_is_held_and_given_back() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), !0b10, "hidden");
        assert_eq!(frame_of(&mut h), 0, "held: nothing to do while it stays hidden");
        // (the game shows it again: hidden again at the next frame)
        game_set(0, 1, true);
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), !0b10);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), u32::MAX, "given back shown, as the game had it");
        frame_of(&mut h);
        assert!(h.hidden.is_empty() && h.table.is_none(), "nothing left: the table taken back");
    }

    #[test]
    fn one_the_game_hid_first_stays_hidden_when_let_go() {
        materials_world();
        game_set(0, 2, false);
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Face", false));
        assert_eq!(frame_of(&mut h), 0, "hidden already");
        assert!(h.set_visible(actor(0), "Mt_Face", true));
        assert_eq!(frame_of(&mut h), 0);
        assert_eq!(bits(0) & 0b100, 0, "the game's hide kept");
    }

    #[test]
    fn what_cannot_be_hidden_is_refused() {
        materials_world();
        let mut h = Hider::new();
        assert!(!h.set_visible(actor(0), "Mt_None", false), "no such material");
        assert!(!h.set_visible(actor(0), "a b", false), "not a name");
        assert!(!h.set_visible(actor(1), "Mt_Hair", false), "no actor there");
        assert!(h.set_visible(actor(0), "Mt_Hair", true), "showing one not hidden");
        // (a unit whose class is another's: not known to have the setter)
        fake::write_u64(UNIT_VTABLE + layout::VTABLE_MATERIAL_SET.offset(), 0x8e60_0000);
        assert!(!h.set_visible(actor(0), "Mt_Hair", false));
        materials_world();
        fake::set_build("test", "another build");
        assert!(!h.set_visible(actor(0), "Mt_Hair", false) && Hider::materials(actor(0)).is_none());
    }

    #[test]
    fn an_actor_gone_is_let_go() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Body", false));
        frame_of(&mut h);
        fake::write_u64(actor(0), 0);
        frame_of(&mut h);
        assert!(h.hidden.is_empty() && h.table.is_none());
    }

    #[test]
    fn a_release_waits_for_the_actors_update_however_long() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        for _ in 0..200 {
            frame_without_update(&mut h);
        }
        assert!(h.table.is_some(), "still being given back");
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), u32::MAX, "given back at the update");
        frame_of(&mut h);
        assert!(h.hidden.is_empty() && h.table.is_none());
    }

    #[test]
    fn an_actor_the_list_lets_go_of_is_given_back_when_it_updates_again() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        assert!(h.set_visible(actor(0), "Mt_Face", false));
        frame_of(&mut h);
        assert_eq!(bits(0), !0b110);
        // (the list's `removed` after missed updates, the actor still there)
        h.let_go(actor(0));
        for _ in 0..10 {
            frame_without_update(&mut h);
        }
        assert_eq!(frame_of(&mut h), 2);
        assert_eq!(bits(0), u32::MAX);
        frame_of(&mut h);
        assert!(h.hidden.is_empty());
    }

    #[test]
    fn a_site_with_the_old_table_does_not_make_the_release() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_without_update(&mut h);
        let old = h.table.clone().unwrap();
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        frame_without_update(&mut h);
        // (a worker that loaded the hide's table before the release was published makes the hide now)
        assert_eq!(update_with(&old), 1);
        assert_eq!(bits(0), !0b10);
        frame_without_update(&mut h);
        assert_eq!(h.hidden.len(), 1, "the hide's acknowledgement is not the release's");
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), u32::MAX);
        frame_of(&mut h);
        assert!(h.hidden.is_empty());
    }

    #[test]
    fn a_unit_the_model_gains_takes_the_hide() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        put_unit2(0);
        frame_of(&mut h);
        assert_eq!(bits_of(unit2(0)), !0b10, "the new unit hidden too");
        assert_eq!(bits(0), !0b10);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        assert_eq!(frame_of(&mut h), 2);
        assert_eq!((bits(0), bits_of(unit2(0))), (u32::MAX, u32::MAX));
    }

    #[test]
    fn a_unit_that_stays_keeps_what_was_seen_of_it() {
        materials_world();
        put_unit2(0);
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        assert_eq!((bits(0), bits_of(unit2(0))), (!0b10, !0b10));
        // (the first unit leaves the model; the second, hidden by the mod, stays)
        set_units(0, &[unit2(0)]);
        frame_of(&mut h);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits_of(unit2(0)), u32::MAX, "shown, as the game had it before the hide");
    }

    #[test]
    fn a_hide_waits_for_its_units_to_come_back() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        // (the model made again: no units for a frame, then its unit back, all shown)
        set_units(0, &[]);
        frame_of(&mut h);
        set_units(0, &[unit(0)]);
        game_set(0, 1, true);
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), !0b10, "hidden again");
    }

    #[test]
    fn a_hide_and_its_release_last_through_a_gap_in_the_model() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        // (held through a gap: the model made again, no units for a few frames, then its unit back)
        set_units(0, &[]);
        for _ in 0..3 {
            frame_of(&mut h);
        }
        set_units(0, &[unit(0)]);
        assert_eq!(frame_of(&mut h), 0, "still hidden: nothing to do");
        // (let go during another gap: given back when the unit comes back, however long it is away)
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        set_units(0, &[]);
        for _ in 0..200 {
            frame_of(&mut h);
        }
        assert!(h.table.is_some(), "still being given back");
        assert_eq!(bits(0), !0b10);
        set_units(0, &[unit(0)]);
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), u32::MAX, "given back shown, as the game had it before the hide");
        frame_of(&mut h);
        assert!(h.hidden.is_empty() && h.table.is_none());
    }

    #[test]
    fn a_release_waits_out_a_unit_whose_resource_cannot_be_read() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        // (the unit still in the model, its resource unreadable for a while: kept, past AWAY_FRAMES too)
        let holder = ptr(ptr(unit(0), layout::UNIT_OWNER).unwrap(), layout::OWNER_RESOURCE).unwrap();
        let res = ptr(holder, layout::RESOURCE_MODEL).unwrap();
        fake::write_u64(holder + layout::RESOURCE_MODEL.offset(), 0);
        for _ in 0..=AWAY_FRAMES + 1 {
            frame_of(&mut h);
        }
        assert!(h.table.is_some(), "still being given back");
        assert_eq!(bits(0), !0b10);
        fake::write_u64(holder + layout::RESOURCE_MODEL.offset(), res);
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), u32::MAX, "given back shown");
        frame_of(&mut h);
        assert!(h.hidden.is_empty() && h.table.is_none());
    }

    #[test]
    fn a_unit_away_is_dropped_once_it_is_no_longer_that_unit() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        set_units(0, &[]);
        frame_of(&mut h);
        assert_eq!(h.hidden.len(), 1, "away: kept");
        // (its memory another object's: its class no longer the unit's)
        fake::write_u64(unit(0) + layout::UNIT_VTABLE.offset(), 0);
        frame_of(&mut h);
        assert!(h.hidden.is_empty() && h.table.is_none(), "gone: dropped unmade");
    }

    #[test]
    fn a_model_made_again_and_again_does_not_pile_up_its_old_units() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        // (the model made again at new addresses, the old units' memory left as it was)
        for i in 0..300 {
            let u = MISC + 0x8_0000 + i * 0x200;
            copy_unit(0, u);
            set_units(0, &[u]);
            for _ in 0..=AWAY_FRAMES {
                frame_of(&mut h);
            }
            assert_eq!(bits_of(u), !0b10, "the new unit takes the hide");
            assert_eq!((h.hidden[0].at.len(), h.table.as_ref().unwrap().e.len()), (1, 1), "the old ones let go of");
        }
        // (let go, the model made again once more: the release, with nothing to give back in the new unit, ends)
        let u = MISC + 0x8_0000 + 300 * 0x200;
        copy_unit(0, u);
        set_units(0, &[u]);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        for _ in 0..=AWAY_FRAMES {
            frame_of(&mut h);
        }
        assert_eq!(bits_of(u), u32::MAX);
        assert!(h.hidden.is_empty() && h.table.is_none());
    }

    #[test]
    fn each_unit_away_waits_its_own_frames() {
        materials_world();
        put_unit2(0);
        let u3 = MISC + 0x8_0000;
        copy_unit(0, u3);
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        // (the second unit leaves, the model keeping the first; the frame before its wait ends, the first leaves too,
        // the model keeping a third)
        set_units(0, &[unit(0)]);
        for _ in 0..AWAY_FRAMES - 1 {
            frame_of(&mut h);
        }
        set_units(0, &[u3]);
        for _ in 0..3 {
            frame_of(&mut h);
        }
        let units = |h: &Hider| h.hidden[0].at.iter().map(|a| a.unit).collect::<Vec<_>>();
        assert!(!units(&h).contains(&unit2(0)), "the second's frames are over");
        assert!(units(&h).contains(&unit(0)), "the first waits its own");
        // (the first back, with what was seen of it: given back shown)
        set_units(0, &[unit(0), u3]);
        frame_of(&mut h);
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        frame_of(&mut h);
        assert_eq!(bits(0), u32::MAX);
    }

    #[test]
    fn a_frame_with_no_units_does_not_start_a_units_wait_again() {
        materials_world();
        put_unit2(0);
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        // (the second unit away while the model keeps the first; a frame with no units just before its wait ends)
        set_units(0, &[unit(0)]);
        for _ in 0..AWAY_FRAMES - 1 {
            frame_of(&mut h);
        }
        set_units(0, &[]);
        frame_of(&mut h);
        set_units(0, &[unit(0)]);
        for _ in 0..2 {
            frame_of(&mut h);
        }
        assert!(h.hidden[0].at.iter().all(|a| a.unit != unit2(0)), "its wait went on: let go of");
    }

    #[test]
    fn an_entry_leaves_a_unit_made_again_for_another_model_alone() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        let t = h.table.clone().unwrap();
        // (the model made again between the table's publication and the actor's update, its unit at the same address)
        remake_unit(0, &["Mt_Eye", "Mt_Hand"]);
        assert_eq!(update_with(&t), 0, "the old index is not set in the new model");
        assert_eq!(bits(0), u32::MAX);
        assert!(site_set(&t, unit(0), 1, true), "the game's own show in the new model goes through");
        // (and a unit no longer in the actor's model, its resource the same)
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        let t = h.table.clone().unwrap();
        set_units(0, &[]);
        assert!(site_set(&t, unit(0), 1, true), "not the actor's now: the game's own");
        // (the next frame: the new model has no such material; nothing of the old entry is published)
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        remake_unit(0, &["Mt_Eye", "Mt_Hand"]);
        frame_of(&mut h);
        assert_eq!(bits(0), u32::MAX);
        assert!(h.table.is_none());
    }

    #[test]
    fn the_games_own_changes_while_held_are_what_is_given_back() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        // (the game shows it while it is held: kept hidden)
        assert!(!game_set_hooked(&h, unit(0), 1, true));
        assert_eq!(bits(0), !0b10);
        // (then the game hides it itself, a tunic put on: let go, it stays hidden)
        assert!(!game_set_hooked(&h, unit(0), 1, false));
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        assert_eq!(frame_of(&mut h), 0);
        assert_eq!(bits(0), !0b10, "the game's hide kept");
        frame_of(&mut h);
        assert!(h.hidden.is_empty());
        // (and the other way: hidden by the game when the hide began, shown by the game while held)
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        assert!(!game_set_hooked(&h, unit(0), 1, true));
        assert!(h.set_visible(actor(0), "Mt_Hair", true));
        assert_eq!(frame_of(&mut h), 1);
        assert_eq!(bits(0), u32::MAX, "the game's show given back");
    }

    #[test]
    fn the_sites_own_calls_go_through_the_setters_site() {
        materials_world();
        let mut h = Hider::new();
        assert!(h.set_visible(actor(0), "Mt_Hair", false));
        frame_of(&mut h);
        let t = h.table.clone().unwrap();
        OURS.with(|o| o.set(Some((unit(0), 1))));
        assert!(site_set(&t, unit(0), 1, true), "the site's own show passes");
        OURS.with(|o| o.set(Some((unit(0), 2))));
        assert!(!site_set(&t, unit(0), 1, true), "a call made from inside the site's own is the game's");
        OURS.with(|o| o.set(None));
        assert!(!site_set(&t, unit(0), 1, true), "the game's is kept hidden");
        assert!(site_set(&t, unit(0), 2, true), "another material is the game's");
        // (the actor made again: the old table's entry no longer its)
        fake::write_u64(actor(0) + actor_layout::COMPONENTS.offset(), components(0) + 0x40);
        assert!(site_set(&t, unit(0), 1, true), "an entry of components gone is left out");
    }

    #[test]
    fn a_material_is_shown_when_any_unit_shows_it() {
        materials_world();
        put_unit2(0);
        set_bit(unit(0), 1, false);
        let all = Hider::materials(actor(0)).unwrap();
        assert!(all.iter().find(|m| m.name == "Mt_Hair").unwrap().shown);
        set_bit(unit2(0), 1, false);
        let all = Hider::materials(actor(0)).unwrap();
        assert!(!all.iter().find(|m| m.name == "Mt_Hair").unwrap().shown);
    }

    #[test]
    fn records_past_the_end_of_memory_read_as_unreadable() {
        materials_world();
        let res = ptr(
            ptr(ptr(unit(0), layout::UNIT_OWNER).unwrap(), layout::OWNER_RESOURCE).unwrap(),
            layout::RESOURCE_MODEL,
        )
        .unwrap();
        // (an array near the end of the address space: nothing read, no overflow)
        fake::write_u64(res + layout::FMDL_MATERIALS.offset(), u64::MAX - 0x10);
        assert!(names(unit(0)).iter().all(String::is_empty));
        assert!(find(actor(0), "Mt_Hair").is_empty());
    }
}
