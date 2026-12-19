//! The markers' pictures: a game texture, by name, bound on the place icon's picture pane (and its shadow's) at each
//! icon update, as the game binds its own: the panes found once a slot (`map.paneRoot`, `map.paneFind`), the texture
//! once a name (the panes' resources' find), then `map.paneBind` before the update draws them.
//!
//! Only on the game's thread, in the icon update's site, with the engine's lock let go: this calls the game. Its own
//! lock ([`CACHE`]) is held over the calls; only icon updates take it.

use std::collections::HashMap;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};

use guest::{CallOpts, GameFn, GuestCtx};

use super::super::{MAX_PICTURE_NAME, MarkerState, Picture};
use super::layers::Placed;
use crate::layout::map as lm;
use crate::locations::Location;
use crate::lock;
use crate::mem;

/// A mod's PNG as a picture: the host's textures (its own file, beside this one's).
pub(crate) mod host;

/// One look of a marker: a picture's texture name, and its shadow's candidates (the first the game has; none: the
/// shadow's pane hidden).
#[derive(Debug, Clone, PartialEq)]
pub struct Look {
    pub picture: String,
    pub shadows: Vec<String>,
}

/// One marker's picture: its place entry's index (its slot's), its looks (the first whose picture the game has), its
/// scale.
#[derive(Debug, Clone, PartialEq)]
pub struct Job {
    pub index: u64,
    pub looks: Vec<Look>,
    pub scale: f32,
    /// A done badge's: the index of the marker it ticks, drawn only when that marker has no checked picture of the
    /// game's (its first look not found), else shrunk to nothing.
    pub badge_of: Option<u64>,
    /// Whether its slot's shadow pane shows: false hides it under any picture, the game's place icon shown while a PNG
    /// is prepared too.
    pub shadow: bool,
}

/// Whether a marker gets a done badge ([`badge_jobs`]): done, drawn with a game picture and no done picture of its own
/// (a PNG's done copy has its tick; a done picture given is the mod's own look).
#[must_use]
pub fn wants_badge(m: &super::super::Marker) -> bool {
    m.state == MarkerState::Done && m.done_picture.is_none() && matches!(m.picture, Picture::Game(_))
}

/// The done badges of markers `of` (their indexes in the place list, each with its marker's scale), written from entry
/// `from`: a tick over each, for a game picture with no checked one (#4048: only a PNG's done copy had a tick).
#[must_use]
pub fn badge_jobs(from: u64, of: &[(u64, f32)]) -> Vec<Job> {
    of.iter()
        .enumerate()
        .map(|(n, &(marker, scale))| Job {
            index: from + n as u64,
            looks: vec![host::tick_look()],
            scale: if scale.is_finite() && scale > 0.0 { scale } else { 1.0 },
            badge_of: Some(marker),
            shadow: true,
        })
        .collect()
}

/// A word put in a texture name before its number: `MapIconTreasure_00` + `Sh` -> `MapIconTreasureSh_00`.
fn with_word(name: &str, word: &str) -> String {
    match name.rfind('_') {
        Some(i) if i + 1 < name.len() && name[i + 1..].bytes().all(|b| b.is_ascii_digit()) => {
            format!("{}{word}{}", &name[..i], &name[i..])
        }
        _ => format!("{name}{word}"),
    }
}

/// The game's name of a picture's shadow (`MapIconTreasureSh_00`).
#[must_use]
pub fn shadow_of(name: &str) -> String {
    with_word(name, "Sh")
}

/// A picture's look, its shadow its own.
fn look(name: &str) -> Look {
    Look { picture: name.to_owned(), shadows: vec![shadow_of(name)] }
}

/// A done marker's looks with no done picture of its own: the game's checked picture where it has one
/// (`MapIconCollectHeartPieceCheck_00`, with its shadow: the tick the game draws on its own collected icons), else the
/// picture as it is (the game has no tick of its own to put over another picture: its check mark on the shadow's pane
/// is not seen).
fn done_looks(name: &str) -> Vec<Look> {
    let check = with_word(name, lm::CHECK_WORD);
    vec![Look { shadows: vec![shadow_of(&check)], picture: check }, look(name)]
}

/// The jobs of the markers written from entry `from`: those drawn with a game texture or a mod's PNG ([`host`]).
#[must_use]
pub fn jobs(from: u64, list: &[&Placed]) -> Vec<Job> {
    list.iter()
        .enumerate()
        .filter_map(|(n, p)| {
            let m = &p.marker;
            let ok = |name: &String| {
                !name.is_empty() && name.len() <= MAX_PICTURE_NAME && name.bytes().all(|b| b.is_ascii_graphic())
            };
            let mut looks = match (&m.state, &m.done_picture, &m.picture) {
                (MarkerState::Done, Some(Picture::Game(d)), _) if ok(d) => vec![look(d)],
                (MarkerState::Done, None, Picture::Game(name)) if ok(name) => done_looks(name),
                (MarkerState::Done, Some(Picture::Texture(d)), _) => vec![host::look(*d)],
                (_, _, Picture::Game(name)) if ok(name) => vec![look(name)],
                (MarkerState::Done, None, Picture::Texture(k)) => vec![host::done_look(*k)],
                (_, _, Picture::Texture(k)) => vec![host::look(*k)],
                _ => return None,
            };
            if !m.shadow {
                looks.iter_mut().for_each(|l| l.shadows.clear());
            }
            Some(Job {
                index: from + n as u64,
                looks,
                scale: if m.scale.is_finite() && m.scale > 0.0 { m.scale } else { 1.0 },
                badge_of: None,
                shadow: m.shadow,
            })
        })
        .collect()
}

/// A texture as the find gives it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Found {
    handle: u64,
    width: u32,
    height: u32,
}

/// A slot's two panes and their textures holders, as found.
#[derive(Debug, Clone, Copy, Default)]
struct SlotPanes {
    panes: [u64; 2],
    textures: [u64; 2],
}

/// What this changed of a slot's panes beyond its pictures, to be undone when no marker wants it (the slot then
/// draws the game's icon, or another marker's).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
struct Touched {
    /// The slot's part when it was changed (a slot made again since is not undone).
    part: u64,
    /// Its shadow pane, hidden.
    hidden: Option<u64>,
    /// Its two panes, scaled.
    scaled: Option<[u64; 2]>,
}

#[derive(Default)]
struct Cache {
    /// By (icons, slot).
    slots: HashMap<(u64, u64), Option<SlotPanes>>,
    /// By (icons, resources, name): `None` when the game has no texture of the name.
    textures: HashMap<(u64, u64, String), Option<Found>>,
    /// Names already said missing.
    said: Vec<String>,
    /// The slots whose panes this hid or scaled, by (icons, slot).
    touched: HashMap<(u64, u64), Touched>,
}

static CACHE: Mutex<Option<Cache>> = Mutex::new(None);

/// Some slot's panes are hidden or scaled by this (the icon update then binds even with no marker, to undo it).
static ANY_TOUCHED: AtomicBool = AtomicBool::new(false);

/// Whether a slot this hid or scaled waits to be put back.
#[must_use]
pub fn any_touched() -> bool {
    ANY_TOUCHED.load(Ordering::Relaxed)
}

/// A slot's panes put back as the game made them: the shadow shown, the scale 1.
fn undo(g: &mut GuestCtx<'_>, f: &Fns, s: &Scratch, t: &Touched) {
    if let (Some(pane), Some(visible)) = (t.hidden, f.visible) {
        let _ = call(g, visible, s, &[pane, 1]);
    }
    if let (Some(panes), Some(scale)) = (t.scaled, f.scale) {
        for pane in panes {
            g.set_vreg_f32(0, 1.0);
            g.set_vreg_f32(1, 1.0);
            g.set_vreg_f32(2, 1.0);
            let _ = call(g, scale, s, &[pane]);
        }
    }
}

/// Whether `slot` is still one of the icons' slots, with the part it had.
fn slot_is(icons: u64, slot: u64, part: u64) -> bool {
    let (Some(slots), Some(count)) = (lm::ICONS_PLACE_SLOTS.read_ptr(icons), lm::ICONS_PLACE_SLOT_COUNT.read(icons))
    else {
        return false;
    };
    (0..u64::from(count.min(4096))).any(|i| mem::read_ptr(slots, 8 * i) == Some(slot))
        && lm::SLOT_PART.read_ptr(slot) == Some(part)
}

/// A page loaded into `icons` (or new icons there): the slots' panes this changed put back (those still the icons'),
/// and what was found for them let go. The game's thread, at the page load's site.
pub fn forget(g: &mut GuestCtx<'_>, icons: u64) {
    let mut guard = lock(&CACHE);
    let Some(c) = guard.as_mut() else { return };
    let undone: Vec<((u64, u64), Touched)> =
        c.touched.iter().filter(|(k, _)| k.0 == icons).map(|(k, t)| (*k, *t)).collect();
    if !undone.is_empty()
        && let Some(f) = fns()
    {
        let s = scratch(g);
        let saved = [g.vreg(0), g.vreg(1), g.vreg(2)];
        for ((_, slot), t) in &undone {
            if slot_is(icons, *slot, t.part) {
                undo(g, &f, &s, t);
            }
        }
        for (i, v) in saved.into_iter().enumerate() {
            g.set_vreg(i, v);
        }
    }
    c.slots.retain(|k, _| k.0 != icons);
    c.textures.retain(|k, _| k.0 != icons);
    c.touched.retain(|k, _| k.0 != icons);
    ANY_TOUCHED.store(!c.touched.is_empty(), Ordering::Relaxed);
}

struct Fns {
    root: GameFn,
    find: GameFn,
    textures: GameFn,
    bind: GameFn,
    scale: Option<GameFn>,
    visible: Option<GameFn>,
}

fn fns() -> Option<Fns> {
    Some(Fns {
        root: Location::map_paneRoot.func()?,
        find: Location::map_paneFind.func()?,
        textures: Location::map_paneTextures.func()?,
        bind: Location::map_paneBind.func()?,
        scale: Location::map_paneScale.func(),
        visible: Location::map_paneVisible.func(),
    })
}

/// Whether this build can bind the markers' game pictures.
#[must_use]
pub fn available() -> bool {
    fns().is_some()
}

/// Scratch below the thread's stack for the calls' strings and records.
struct Scratch {
    sp: u64,
    name: u64,
    found: u64,
}

fn scratch(g: &GuestCtx<'_>) -> Scratch {
    let base = (g.sp() - 0x800) & !0xf;
    Scratch { sp: base, name: base + 0x100, found: base + 0x80 }
}

fn call(g: &mut GuestCtx<'_>, f: GameFn, s: &Scratch, args: &[u64]) -> Option<u64> {
    g.call_with(f, CallOpts { sp: s.sp, x8: None, lr: None }, args).ok().map(|r| r.x0)
}

fn put_name(s: &Scratch, name: &str) -> bool {
    let mut b = name.as_bytes().to_vec();
    b.push(0);
    mem::write_bytes(s.name, 0, &b)
}

/// A slot's panes and their textures holders.
fn find_panes(g: &mut GuestCtx<'_>, f: &Fns, s: &Scratch, slot: u64) -> Option<SlotPanes> {
    let part = lm::SLOT_PART.read_ptr(slot)?;
    let root = call(g, f.root, s, &[part + lm::PART_LAYOUT]).filter(|&p| p != 0)?;
    let mut out = SlotPanes::default();
    for (i, name) in [lm::ICON_PICTURE_PANE, lm::ICON_SHADOW_PANE].into_iter().enumerate() {
        if !put_name(s, name) {
            return None;
        }
        let pane = call(g, f.find, s, &[root, s.name, 1]).filter(|&p| p != 0)?;
        let holder = call(g, f.textures, s, &[pane]).filter(|&p| p != 0)?;
        out.panes[i] = pane;
        out.textures[i] = lm::PANE_TEXTURES.read_ptr(holder)?;
    }
    Some(out)
}

/// A texture of the panes' resources by name.
fn find_texture(g: &mut GuestCtx<'_>, s: &Scratch, resources: u64, name: &str) -> Option<Found> {
    let entry = mem::read_ptr(resources, 0).and_then(|vt| mem::read_ptr(vt, lm::RESOURCES_FIND_ENTRY))?;
    if !put_name(s, name) {
        return None;
    }
    let mut blank = [0u8; lm::FOUND_SIZE as usize];
    blank[..8].copy_from_slice(&u64::MAX.to_le_bytes());
    if !mem::write_bytes(s.found, 0, &blank) {
        return None;
    }
    call(g, GameFn(entry), s, &[resources, s.found, s.name])?;
    let handle = mem::read::<u64>(s.found, 0)?;
    (handle != u64::MAX).then(|| Found {
        handle,
        width: mem::read::<u32>(s.found, lm::FOUND_WIDTH).unwrap_or(0),
        height: mem::read::<u32>(s.found, lm::FOUND_HEIGHT).unwrap_or(0),
    })
}

/// The jobs' pictures bound on their slots' panes, before the icon update draws them.
pub fn bind(g: &mut GuestCtx<'_>, icons: u64, jobs: &[Job]) {
    let Some(f) = fns() else { return };
    let (Some(slots), Some(count)) = (lm::ICONS_PLACE_SLOTS.read_ptr(icons), lm::ICONS_PLACE_SLOT_COUNT.read(icons))
    else {
        return;
    };
    let s = scratch(g);
    // (s0 to s2 carry the scale's arguments: the entry's own put back after)
    let saved = [g.vreg(0), g.vreg(1), g.vreg(2)];
    let mut guard = lock(&CACHE);
    let c = guard.get_or_insert_with(Cache::default);
    let mut kept: Vec<(u64, u64)> = Vec::new();
    // (the markers drawn with the game's checked picture: their badges shrunk to nothing, the game's tick is there)
    let mut game_ticked: Vec<u64> = Vec::new();
    for job in jobs {
        if job.index >= u64::from(count) {
            continue;
        }
        let Some(slot) = mem::read_ptr(slots, 8 * job.index) else { continue };
        let panes = match c.slots.get(&(icons, slot)) {
            Some(p) => *p,
            None => {
                let p = find_panes(g, &f, &s, slot);
                if p.is_none() {
                    host_sys::log::warn(&format!("map: a marker's slot {slot:#x} has no picture pane"));
                }
                c.slots.insert((icons, slot), p);
                p
            }
        };
        let Some(panes) = panes else { continue };
        let found = |c: &mut Cache, g: &mut GuestCtx<'_>, pane: usize, name: &String| -> Option<Found> {
            if let Some(t) = host::found(name) {
                return t;
            }
            let resources = lm::TEXTURES_RESOURCES.read_ptr(panes.textures[pane])?;
            let key = (icons, resources, name.clone());
            if let Some(t) = c.textures.get(&key) {
                return *t;
            }
            let t = find_texture(g, &s, resources, name);
            match t {
                Some(t) => host_sys::log::info(&format!(
                    "map: picture {name} found ({}x{}, handle {:#x})",
                    t.width, t.height, t.handle
                )),
                None if !c.said.contains(name) => {
                    host_sys::log::info(&format!("map: the game has no map picture {name}"));
                    c.said.push(name.clone());
                }
                None => {}
            }
            c.textures.insert(key, t);
            t
        };
        // (the first look whose picture the game has, and the first of its shadows it has)
        let mut chosen = None;
        for (i, look) in job.looks.iter().enumerate() {
            if let Some(t) = found(c, g, 0, &look.picture) {
                let shadow = look.shadows.iter().find_map(|n| found(c, g, 1, n));
                chosen = Some((t, shadow));
                if i == 0 && job.looks.len() > 1 && job.badge_of.is_none() {
                    game_ticked.push(job.index);
                }
                break;
            }
        }
        // (no picture yet, its PNG being prepared: the game's place icon left as it is, its shadow hidden when the
        //  marker has none)
        if chosen.is_none() && job.shadow {
            continue;
        }
        let shadow = chosen.and_then(|(_, s)| s);
        let job_scale = match chosen {
            Some(_) if job.badge_of.is_some_and(|m| game_ticked.contains(&m)) => 0.0,
            Some(_) => job.scale,
            None => 1.0,
        };
        for (pane, t) in [(0, chosen.map(|(p, _)| p)), (1, shadow)] {
            let Some(t) = t else { continue };
            if mem::write::<u64>(s.found, 0, t.handle) {
                let _ = call(
                    g,
                    f.bind,
                    &s,
                    &[panes.textures[pane], s.found, lm::PANE_TEXMAP, u64::from(t.width), u64::from(t.height)],
                );
            }
        }
        let key = (icons, slot);
        let was = c.touched.get(&key).copied().unwrap_or_default();
        let mut now = Touched { part: lm::SLOT_PART.read_ptr(slot).unwrap_or(0), ..Touched::default() };
        // (a shadow the game has not: the default icon's hidden, not left under another picture; one it has: shown)
        if let Some(visible) = f.visible {
            let shadow_pane = panes.panes[1];
            if shadow.is_none() {
                if was.hidden.is_none() {
                    let _ = call(g, visible, &s, &[shadow_pane, 0]);
                }
                now.hidden = Some(shadow_pane);
            } else if let Some(p) = was.hidden {
                let _ = call(g, visible, &s, &[p, 1]);
            }
        }
        #[allow(clippy::float_cmp, reason = "1 exactly is the game's own size")]
        let scaled = job_scale != 1.0;
        if let Some(scale) = f.scale
            && (scaled || was.scaled.is_some())
        {
            for pane in panes.panes {
                g.set_vreg_f32(0, job_scale);
                g.set_vreg_f32(1, job_scale);
                g.set_vreg_f32(2, 1.0);
                let _ = call(g, scale, &s, &[pane]);
            }
            now.scaled = scaled.then_some(panes.panes);
        }
        if now.hidden.is_some() || now.scaled.is_some() {
            c.touched.insert(key, now);
            kept.push(key);
        } else {
            c.touched.remove(&key);
        }
    }
    // (a slot this changed that no marker of a picture has now: put back, for the game's icon or another marker's)
    let back: Vec<((u64, u64), Touched)> =
        c.touched.iter().filter(|(k, _)| k.0 == icons && !kept.contains(k)).map(|(k, t)| (*k, *t)).collect();
    for (k, t) in back {
        c.touched.remove(&k);
        undo(g, &f, &s, &t);
    }
    ANY_TOUCHED.store(!c.touched.is_empty(), Ordering::Relaxed);
    for (i, v) in saved.into_iter().enumerate() {
        g.set_vreg(i, v);
    }
}

#[cfg(test)]
mod tests {
    use std::sync::Arc;

    use super::super::super::{LayerKey, Marker};
    use super::*;

    #[test]
    fn a_shadow_is_named_before_its_number() {
        assert_eq!(shadow_of("MapIconTreasure_00"), "MapIconTreasureSh_00");
        assert_eq!(shadow_of("MapIconPoe"), "MapIconPoeSh");
        assert_eq!(shadow_of("Odd_"), "Odd_Sh");
        assert_eq!(with_word("MapIconCollectHeartPiece_00", lm::CHECK_WORD), "MapIconCollectHeartPieceCheck_00");
    }

    /// A done marker of a game picture gets a badge (the tick alone, over it, written after the markers); a PNG's
    /// (its done copy is ticked), one with a done picture of its own, or one not done gets none (#4048).
    #[test]
    fn a_done_game_picture_gets_a_tick_badge() {
        let mut m = super::super::layers::tests_marker("a");
        assert!(!wants_badge(&m), "not done");
        m.state = MarkerState::Done;
        assert!(wants_badge(&m));
        m.done_picture = Some(Picture::Game("MapIconTreasureCheck_00".into()));
        assert!(!wants_badge(&m), "its own done picture");
        m.done_picture = None;
        m.picture = Picture::Texture(7);
        assert!(!wants_badge(&m), "a PNG: its done copy has the tick");
        let jobs = badge_jobs(12, &[(3, 1.5), (5, f32::NAN)]);
        assert_eq!(
            jobs.iter().map(|j| (j.index, j.badge_of, j.scale)).collect::<Vec<_>>(),
            [(12, Some(3), 1.5), (13, Some(5), 1.0)]
        );
        assert_eq!(jobs[0].looks, [host::tick_look()]);
        assert!(jobs[0].looks[0].shadows.is_empty(), "no shadow under the tick");
    }

    #[test]
    fn a_done_marker_looks_checked_where_the_game_has_it() {
        let d = done_looks("MapIconCollectHeartPiece_00");
        assert_eq!(d[0].picture, "MapIconCollectHeartPieceCheck_00");
        assert_eq!(d[0].shadows, ["MapIconCollectHeartPieceCheckSh_00"]);
        assert_eq!(d[1], look("MapIconCollectHeartPiece_00"));
    }

    /// A marker with its shadow off has none in any look (its pane hidden, as under the tick): a game picture's, its
    /// checked one's and a PNG's, done or not.
    #[test]
    fn a_marker_with_its_shadow_off_has_none_in_any_look() {
        let layer = Arc::new(LayerKey { owner: 1, name: "l".into(), order: 0 });
        for shadow in [true, false] {
            let placed: Vec<Placed> = [
                (Picture::Game("MapIconTreasure_00".into()), MarkerState::Todo),
                (Picture::Game("MapIconCollectHeartPiece_00".into()), MarkerState::Done),
                (Picture::Texture(7), MarkerState::Todo),
                (Picture::Texture(7), MarkerState::Done),
            ]
            .into_iter()
            .map(|(picture, state)| Placed {
                layer: Arc::clone(&layer),
                marker: Marker { picture, state, shadow, ..super::super::layers::tests_marker("a") },
            })
            .collect();
            let looks: Vec<Look> =
                jobs(0, &placed.iter().collect::<Vec<_>>()).into_iter().flat_map(|j| j.looks).collect();
            let jobs = jobs(0, &placed.iter().collect::<Vec<_>>());
            assert!(jobs.iter().all(|j| j.shadow == shadow), "said to the bind, for a picture not ready too");
            assert_eq!(looks.len(), 5, "the done heart piece's checked picture, then its own");
            assert!(looks.iter().all(|l| l.shadows.is_empty() != shadow), "shadow {shadow}: {looks:?}");
        }
    }
}
