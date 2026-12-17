//! The mods' marker layers, pure: the store (checked against the limits), each page's markers in draw order, and
//! what one map screen shows of them now (its kind, its floor), capped to the room its pools have.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::sync::Arc;

use super::super::{LayerKey, MAX_LAYERS_PER_MOD, MAX_MARKERS_PER_PAGE, MapKind, Marker, MarkerState, Spot};

/// A layer's error, naming the limit.
pub const ERR_LAYERS: &str = "MAX_LAYERS_PER_MOD";
/// ... the markers a page holds.
pub const ERR_MARKERS: &str = "MAX_MARKERS_PER_PAGE";
/// ... two markers of one id in a layer.
pub const ERR_DUPLICATE: &str = "a marker's id is used twice in the layer";
/// ... a number that is no number.
pub const ERR_NOT_FINITE: &str = "a marker's position or scale is not a finite number";

/// A layer as kept: its key (with its order) and its markers by id.
#[derive(Debug, Clone, PartialEq)]
struct Layer {
    key: LayerKey,
    markers: Vec<Marker>,
}

/// One marker as a page draws it.
#[derive(Debug, Clone, PartialEq)]
pub struct Placed {
    pub layer: Arc<LayerKey>,
    pub marker: Marker,
}

/// Every layer, by (owner, name).
#[derive(Debug, Clone, Default)]
pub struct Store {
    layers: BTreeMap<(u32, String), Layer>,
}

/// What a change of a layer did.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Diff {
    pub added: usize,
    pub removed: usize,
    pub changed: usize,
    /// Its order changed (every page it is on is drawn again).
    pub reordered: bool,
}

impl Diff {
    #[must_use]
    pub fn any(&self) -> bool {
        self.added + self.removed + self.changed > 0 || self.reordered
    }
}

/// The markers' change between two lists, by id.
#[must_use]
pub fn diff(old: &[Marker], new: &[Marker]) -> Diff {
    let before: HashMap<&str, &Marker> = old.iter().map(|m| (m.id.as_str(), m)).collect();
    let mut d = Diff::default();
    let mut seen = HashSet::new();
    for m in new {
        seen.insert(m.id.as_str());
        match before.get(m.id.as_str()) {
            None => d.added += 1,
            Some(o) if *o != m => d.changed += 1,
            Some(_) => {}
        }
    }
    d.removed = old.iter().filter(|m| !seen.contains(m.id.as_str())).count();
    // (the markers both have, in another order: drawn in another order, as the screens' room takes them in order)
    let kept: Vec<&str> = old.iter().map(|m| m.id.as_str()).filter(|i| seen.contains(i)).collect();
    d.reordered = !kept.iter().copied().eq(new.iter().map(|m| m.id.as_str()).filter(|i| before.contains_key(i)));
    d
}

fn counts(layers: &BTreeMap<(u32, String), Layer>, skip: Option<&(u32, String)>) -> HashMap<String, usize> {
    let mut n = HashMap::new();
    for (k, l) in layers {
        if Some(k) == skip {
            continue;
        }
        for m in &l.markers {
            *n.entry(m.spot.page.clone()).or_insert(0) += 1;
        }
    }
    n
}

impl Store {
    /// The markers on a page, every layer's but `except`'s.
    #[must_use]
    pub fn on_page(&self, page: &str, except: Option<&LayerKey>) -> usize {
        let skip = except.map(|k| (k.owner, k.name.clone()));
        self.layers
            .iter()
            .filter(|(k, _)| Some(*k) != skip.as_ref())
            .map(|(_, l)| l.markers.iter().filter(|m| m.spot.page == page).count())
            .sum()
    }

    /// Replace a layer's markers: what changed, or the limit hit (the store unchanged). The limit is the page's, every
    /// mod's layers together: the screens' room ([`super::page_room`] says what is left).
    pub fn set(&mut self, key: &LayerKey, markers: Vec<Marker>) -> Result<Diff, &'static str> {
        let k = (key.owner, key.name.clone());
        let mut ids = HashSet::new();
        for m in &markers {
            if !ids.insert(m.id.as_str()) {
                return Err(ERR_DUPLICATE);
            }
            if !(m.spot.xz[0].is_finite() && m.spot.xz[1].is_finite() && m.scale.is_finite()) {
                return Err(ERR_NOT_FINITE);
            }
        }
        if !self.layers.contains_key(&k)
            && self.layers.keys().filter(|(o, _)| *o == key.owner).count() >= MAX_LAYERS_PER_MOD
        {
            return Err(ERR_LAYERS);
        }
        let mut per_page = counts(&self.layers, Some(&k));
        for m in &markers {
            let n = per_page.entry(m.spot.page.clone()).or_insert(0);
            *n += 1;
            if *n > MAX_MARKERS_PER_PAGE {
                return Err(ERR_MARKERS);
            }
        }
        let old = self.layers.get(&k);
        let mut d = diff(old.map_or(&[][..], |l| &l.markers), &markers);
        d.reordered |= old.is_some_and(|l| l.key.order != key.order);
        self.layers.insert(k, Layer { key: key.clone(), markers });
        Ok(d)
    }

    /// Several layers changed at once, checked as one: `removed` dropped and each of `set` replaced, the limits held
    /// by the result alone (a page's room, a mod's layers), so changes that pass through a state over a limit one at
    /// a time (a page vacated by one layer and filled by another) are taken. Whether anything changed, or the limit
    /// hit (the store unchanged).
    pub fn set_many(&mut self, removed: &[LayerKey], set: Vec<(LayerKey, Vec<Marker>)>) -> Result<bool, &'static str> {
        let mut next = self.layers.clone();
        let mut any = false;
        for k in removed {
            any |= next.remove(&(k.owner, k.name.clone())).is_some();
        }
        let mut touched = Vec::new();
        for (key, markers) in set {
            let mut ids = HashSet::new();
            for m in &markers {
                if !ids.insert(m.id.as_str()) {
                    return Err(ERR_DUPLICATE);
                }
                if !(m.spot.xz[0].is_finite() && m.spot.xz[1].is_finite() && m.scale.is_finite()) {
                    return Err(ERR_NOT_FINITE);
                }
            }
            let k = (key.owner, key.name.clone());
            let old = next.get(&k);
            let d = diff(old.map_or(&[][..], |l| &l.markers), &markers);
            any |= d.any() || old.is_none_or(|l| l.key.order != key.order);
            touched.push(key.owner);
            next.insert(k, Layer { key, markers });
        }
        for owner in touched {
            if next.keys().filter(|(o, _)| *o == owner).count() > MAX_LAYERS_PER_MOD {
                return Err(ERR_LAYERS);
            }
        }
        if counts(&next, None).values().any(|n| *n > MAX_MARKERS_PER_PAGE) {
            return Err(ERR_MARKERS);
        }
        self.layers = next;
        Ok(any)
    }

    /// Drop a layer: whether it was there.
    pub fn remove(&mut self, key: &LayerKey) -> bool {
        self.layers.remove(&(key.owner, key.name.clone())).is_some()
    }

    /// Drop every layer of a mod: whether any was there.
    pub fn remove_owner(&mut self, owner: u32) -> bool {
        let before = self.layers.len();
        self.layers.retain(|(o, _), _| *o != owner);
        before != self.layers.len()
    }

    /// Each page's markers in draw order: the layers by (order, owner, name), each layer's in its own order.
    #[must_use]
    pub fn pages(&self) -> HashMap<String, Vec<Placed>> {
        let mut layers: Vec<&Layer> = self.layers.values().collect();
        layers.sort_by(|a, b| (a.key.order, a.key.owner, &a.key.name).cmp(&(b.key.order, b.key.owner, &b.key.name)));
        let mut pages: HashMap<String, Vec<Placed>> = HashMap::new();
        for l in layers {
            let key = Arc::new(l.key.clone());
            for m in &l.markers {
                pages.entry(m.spot.page.clone()).or_default().push(Placed { layer: key.clone(), marker: m.clone() });
            }
        }
        pages
    }

    /// Whether any layer has a marker.
    #[must_use]
    /// A marker's spot as last set (whatever its state), by its layer's owner and name.
    pub fn spot(&self, owner: u32, layer: &str, id: &str) -> Option<Spot> {
        let l = self.layers.get(&(owner, layer.to_owned()))?;
        l.markers.iter().find(|m| m.id == id).map(|m| m.spot.clone())
    }

    pub fn is_empty(&self) -> bool {
        self.layers.values().all(|l| l.markers.is_empty())
    }
}

/// What a map screen shows of a page's markers: those not hidden, on its kind, on its floor (a marker of every floor
/// on each), at most `room`.
#[must_use]
pub fn shown(page: &[Placed], kind: MapKind, floor: Option<i32>, room: usize) -> Vec<&Placed> {
    page.iter()
        .filter(|p| p.marker.state != MarkerState::Hidden)
        .filter(|p| match kind {
            MapKind::Pause => p.marker.on_pause,
            MapKind::Minimap => p.marker.on_minimap,
        })
        .filter(|p| match (p.marker.spot.floor, floor) {
            (Some(m), Some(f)) => m == f,
            _ => true,
        })
        .take(room)
        .collect()
}

/// A marker for the engine's tests.
#[cfg(test)]
pub fn tests_marker(id: &str) -> Marker {
    Marker {
        id: id.into(),
        spot: Spot { page: "P".into(), xz: [1.0, 2.0], floor: None },
        picture: super::super::Picture::Game("MapIconTreasure_00".into()),
        done_picture: None,
        state: MarkerState::Todo,
        on_pause: true,
        on_minimap: true,
        scale: 1.0,
        badges: Vec::new(),
        shadow: true,
    }
}

#[cfg(test)]
mod tests {
    use super::super::super::Picture;
    use super::*;

    fn m(id: &str, page: &str, floor: Option<i32>) -> Marker {
        Marker {
            id: id.into(),
            spot: Spot { page: page.into(), xz: [1.0, 2.0], floor },
            picture: Picture::Game("MapIconTreasure_00".into()),
            done_picture: None,
            state: MarkerState::Todo,
            on_pause: true,
            on_minimap: true,
            scale: 1.0,
            badges: Vec::new(),
            shadow: true,
        }
    }

    fn key(owner: u32, name: &str, order: i32) -> LayerKey {
        LayerKey { owner, name: name.into(), order }
    }

    #[test]
    fn a_layer_is_diffed_by_id() {
        let mut s = Store::default();
        let d = s.set(&key(1, "a", 0), vec![m("x", "P", None), m("y", "P", None)]).unwrap();
        assert_eq!(d, Diff { added: 2, ..Diff::default() });
        let mut y = m("y", "P", None);
        y.state = MarkerState::Done;
        let d = s.set(&key(1, "a", 0), vec![y.clone(), m("z", "P", None)]).unwrap();
        assert_eq!(d, Diff { added: 1, removed: 1, changed: 1, reordered: false });
        let d = s.set(&key(1, "a", 0), vec![y.clone(), m("z", "P", None)]).unwrap();
        assert!(!d.any());
        assert!(s.set(&key(1, "a", 5), vec![y, m("z", "P", None)]).unwrap().reordered);
    }

    #[test]
    fn the_limits_hold_and_leave_the_store() {
        let mut s = Store::default();
        assert_eq!(s.set(&key(1, "a", 0), vec![m("x", "P", None), m("x", "P", None)]), Err(ERR_DUPLICATE));
        let mut nan = m("x", "P", None);
        nan.spot.xz[0] = f32::NAN;
        assert_eq!(s.set(&key(1, "a", 0), vec![nan]), Err(ERR_NOT_FINITE));
        for i in 0..MAX_LAYERS_PER_MOD {
            s.set(&key(1, &format!("l{i}"), 0), Vec::new()).unwrap();
        }
        assert_eq!(s.set(&key(1, "more", 0), Vec::new()), Err(ERR_LAYERS));
        // (another mod's layers are its own; an existing layer may be set again)
        s.set(&key(2, "more", 0), Vec::new()).unwrap();
        s.set(&key(1, "l0", 0), Vec::new()).unwrap();
        let many: Vec<Marker> = (0..MAX_MARKERS_PER_PAGE).map(|i| m(&i.to_string(), "P", None)).collect();
        s.set(&key(2, "more", 0), many).unwrap();
        assert_eq!(s.set(&key(1, "l1", 0), vec![m("one", "P", None)]), Err(ERR_MARKERS));
        // (on another page it fits; the same layer set again counts once)
        s.set(&key(1, "l1", 0), vec![m("one", "Q", None)]).unwrap();
        let again: Vec<Marker> = (0..MAX_MARKERS_PER_PAGE).map(|i| m(&i.to_string(), "P", None)).collect();
        s.set(&key(2, "more", 0), again).unwrap();
        assert!(s.remove_owner(2));
        s.set(&key(1, "l1", 0), vec![m("one", "P", None)]).unwrap();
    }

    #[test]
    fn pages_draw_by_order_then_owner_then_name() {
        let mut s = Store::default();
        s.set(&key(2, "b", 0), vec![m("2b", "P", None)]).unwrap();
        s.set(&key(1, "z", 0), vec![m("1z", "P", None)]).unwrap();
        s.set(&key(9, "a", -1), vec![m("9a", "P", None), m("q", "Q", None)]).unwrap();
        let pages = s.pages();
        let ids: Vec<&str> = pages["P"].iter().map(|p| p.marker.id.as_str()).collect();
        assert_eq!(ids, ["9a", "1z", "2b"]);
        assert_eq!(pages["Q"].len(), 1);
        assert!(s.remove(&key(9, "a", -1)));
        assert!(!s.pages().contains_key("Q"));
    }

    #[test]
    fn a_screen_shows_its_kind_and_floor() {
        let mut s = Store::default();
        let mut hidden = m("h", "P", None);
        hidden.state = MarkerState::Hidden;
        let mut pause_only = m("p", "P", None);
        pause_only.on_minimap = false;
        let mut done = m("d", "P", Some(1));
        done.state = MarkerState::Done;
        done.done_picture = Some(Picture::Texture(7));
        s.set(&key(1, "a", 0), vec![hidden, pause_only, m("f0", "P", Some(0)), done, m("all", "P", None)]).unwrap();
        let pages = s.pages();
        let ids = |kind, floor, room| -> Vec<String> {
            shown(&pages["P"], kind, floor, room).iter().map(|p| p.marker.id.clone()).collect()
        };
        assert_eq!(ids(MapKind::Pause, Some(0), 10), ["p", "f0", "all"]);
        assert_eq!(ids(MapKind::Minimap, Some(1), 10), ["d", "all"]);
        assert_eq!(ids(MapKind::Pause, None, 10), ["p", "f0", "d", "all"]);
        assert_eq!(ids(MapKind::Pause, None, 2), ["p", "f0"]);
    }

    #[test]
    fn a_pages_markers_are_counted_across_mods() {
        let mut s = Store::default();
        let a = LayerKey { owner: 1, name: "a".into(), order: 0 };
        let b = LayerKey { owner: 2, name: "b".into(), order: 0 };
        s.set(&a, vec![m("1", "P", None), m("2", "Q", None)]).unwrap();
        s.set(&b, vec![m("1", "P", None)]).unwrap();
        assert_eq!(s.on_page("P", None), 2);
        assert_eq!(s.on_page("P", Some(&a)), 1, "but the layer being replaced");
        assert_eq!(s.on_page("R", None), 0);
    }

    #[test]
    fn layers_changed_together_are_checked_by_the_result() {
        let mut s = Store::default();
        let full = |page: &str, tag: &str| -> Vec<Marker> {
            (0..MAX_MARKERS_PER_PAGE).map(|i| m(&format!("{tag}{i}"), page, None)).collect()
        };
        let (a, b) = (key(1, "a", 0), key(1, "b", 0));
        s.set(&a, full("P", "a")).unwrap();
        s.set(&b, full("Q", "b")).unwrap();
        // (one at a time, either order passes a page over its room: a is still on P when b moves there)
        assert_eq!(s.clone().set(&b, full("P", "b")), Err(ERR_MARKERS));
        assert_eq!(s.set_many(&[], vec![(a.clone(), full("Q", "a")), (b.clone(), full("P", "b"))]), Ok(true));
        assert_eq!((s.on_page("P", None), s.on_page("Q", None)), (MAX_MARKERS_PER_PAGE, MAX_MARKERS_PER_PAGE));
        let before = s.clone();
        assert_eq!(s.set_many(&[], vec![(a.clone(), full("P", "c"))]), Err(ERR_MARKERS), "the result over");
        assert_eq!(s.on_page("P", None), before.on_page("P", None), "the store unchanged");
        assert_eq!(s.set_many(&[b], vec![(a, full("P", "d"))]), Ok(true), "a layer removed makes room");
    }

    #[test]
    fn markers_given_again_in_another_order_are_a_change() {
        let mut s = Store::default();
        let k = key(1, "a", 0);
        s.set(&k, vec![m("a", "P", None), m("b", "P", None)]).unwrap();
        assert!(!s.set(&k, vec![m("a", "P", None), m("b", "P", None)]).unwrap().any(), "the same: no change");
        let d = s.set(&k, vec![m("b", "P", None), m("a", "P", None)]).unwrap();
        assert!(d.any() && d.reordered && d.changed == 0, "{d:?}");
    }
}
