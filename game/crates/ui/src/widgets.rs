//! The behaviour primitives' own state, the UI thread's, by (mod, node): what the player does that the mod has not
//! answered yet (a scroll's offset, a Tabs' tab, a List's selection, a window's place and size while dragged, a text
//! being typed, a Keybind waiting), and the rules that turn input into a value. The value shown is always the mod's
//! (its props) but for a text being typed and a window being dragged, as in the old UI.

use std::collections::HashMap;

use crate::ops::{Kind, NodeProps};

/// A node's key: its mod's serial and its id.
pub type Key = (u32, u32);

/// A window's place as the player left it: its frame's top-left and size, virtual px.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Place {
    /// Its frame's top-left.
    pub x: f32,
    /// Likewise.
    pub y: f32,
    /// Its width (0: its own).
    pub w: f32,
    /// Its body's height (0: its own).
    pub h: f32,
    /// The props it was dropped against (x, y, width, height): when the mod gives others, its own win again.
    pub against: [Option<f32>; 4],
}

/// What the player drags.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Drag {
    /// A window by its title bar, from where the pointer took it (its offset into the frame).
    Move(Key, [f32; 2]),
    /// A window by its grip.
    Resize(Key, [f32; 2]),
    /// A Slider's thumb.
    Slider(Key),
    /// A Compare's divider.
    Compare(Key),
    /// A Scroll's content by the pointer (touch-like), from its offset then.
    Scroll(Key, f32, f32),
}

/// Every behaviour state.
#[derive(Debug, Default)]
pub struct Widgets {
    /// Scroll and List offsets, virtual px (x, y).
    pub scroll: HashMap<Key, [f32; 2]>,
    /// A Scroll or List was at its end (for `follow="end"`).
    pub at_end: HashMap<Key, bool>,
    /// An uncontrolled Tabs' tab.
    pub tab: HashMap<Key, u32>,
    /// A List's selection since the player moved it (until the mod's `selected` changes).
    pub list: HashMap<Key, (u32, Option<u32>)>,
    /// A List's items that show, as told to the mod.
    pub range: HashMap<Key, (u32, u32)>,
    /// Windows' places as the player left them.
    pub places: HashMap<Key, Place>,
    /// Windows the player closed (hidden at once; open again when the mod mounts them again).
    pub closed: HashMap<Key, bool>,
    /// The drag in progress.
    pub drag: Option<Drag>,
    /// The Keybind waiting for a key.
    pub listening: Option<Key>,
    /// The laid-out sizes told to the mods (onLayout).
    pub sizes: HashMap<Key, [f32; 2]>,
    /// A Slider's value while dragged with `commitOnRelease` (sent as the drag ends).
    pub pending: HashMap<Key, f64>,
}

impl Widgets {
    /// The tab a Tabs shows: the mod's `selected`, else the player's, else the first.
    #[must_use]
    pub fn tab_of(&self, k: Key, p: &NodeProps) -> u32 {
        p.selected_index.or_else(|| self.tab.get(&k).copied()).unwrap_or(0)
    }

    /// A List's selection: the player's while the mod's `selected` is what it was when the player moved it, else the
    /// mod's.
    #[must_use]
    pub fn selected_of(&self, k: Key, p: &NodeProps) -> Option<u32> {
        match self.list.get(&k) {
            Some((mine, against)) if *against == p.selected_index => Some(*mine),
            _ => p.selected_index,
        }
    }

    /// Everything of a mod's let go.
    pub fn forget_mod(&mut self, serial: u32) {
        let keep = |k: &Key| k.0 != serial;
        self.scroll.retain(|k, _| keep(k));
        self.at_end.retain(|k, _| keep(k));
        self.tab.retain(|k, _| keep(k));
        self.list.retain(|k, _| keep(k));
        self.range.retain(|k, _| keep(k));
        self.places.retain(|k, _| keep(k));
        self.closed.retain(|k, _| keep(k));
        self.sizes.retain(|k, _| keep(k));
        self.pending.retain(|k, _| keep(k));
        if self.listening.is_some_and(|k| k.0 == serial) {
            self.listening = None;
        }
        self.drag = None;
    }
}

/// A Slider's value moved by `dir` steps (an arrow), or set from a share of its track (the pointer), kept between
/// its min and max and on its step.
#[must_use]
pub fn slider_value(p: &NodeProps, from: f64, dir: i32, share: Option<f64>) -> f64 {
    let (lo, hi) = (p.min, p.max.max(p.min));
    let step = if p.step > 0.0 { p.step } else { (hi - lo) / 100.0 };
    let v = match share {
        Some(s) => lo + s.clamp(0.0, 1.0) * (hi - lo),
        None => from + f64::from(dir) * step,
    };
    let v = if step > 0.0 { lo + ((v - lo) / step).round() * step } else { v };
    v.clamp(lo, hi)
}

/// A Choice's index moved by `dir`, round at its ends.
#[must_use]
pub fn choice_value(p: &NodeProps, dir: i32) -> f64 {
    let n = i64::try_from(p.options.len()).unwrap_or(0);
    if n == 0 {
        return 0.0;
    }
    #[allow(clippy::cast_possible_truncation)]
    let at = p.value as i64;
    #[allow(clippy::cast_precision_loss)]
    let v = (at + i64::from(dir)).rem_euclid(n) as f64;
    v
}

/// The first and last items of a List that show in a view of `view` px scrolled by `offset`, with `spare` more each
/// way: what the mod is asked to render. The view's, whatever the count: the mod renders those of them it has (a list
/// that grows shows its new rows at once, not a frame after a range moved on by its count).
#[must_use]
pub fn list_range(p: &NodeProps, offset: f32, view: f32, spare: u32) -> (u32, u32) {
    if p.item_size <= 0.0 {
        return (0, 0);
    }
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
    let first = (offset.max(0.0) / p.item_size).floor() as u32;
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
    let last = ((offset.max(0.0) + view.max(0.0)) / p.item_size).ceil() as u32;
    (first.saturating_sub(spare), last.saturating_add(spare))
}

/// Whether a kind's state block applies by the focus being on it or inside it.
#[must_use]
pub fn takes_states(kind: Kind) -> bool {
    kind.focusable() || kind == Kind::List
}

/// A key's name by its Windows virtual-key code (the old UI's `key_name`), as a Keybind's value.
#[must_use]
pub fn key_name(vk: u16) -> Option<String> {
    let c = u8::try_from(vk).ok()?;
    if c.is_ascii_uppercase() || c.is_ascii_digit() {
        return Some(char::from(c).to_string());
    }
    if (0x70..=0x87).contains(&c) {
        return Some(format!("F{}", c - 0x6F));
    }
    if (0x60..=0x69).contains(&c) {
        return Some(format!("Num{}", c - 0x60));
    }
    Some(
        match c {
            0x08 => "Backspace",
            0x09 => "Tab",
            0x0D => "Enter",
            0x10 => "Shift",
            0x11 => "Ctrl",
            0x12 => "Alt",
            0x20 => "Space",
            0x21 => "PageUp",
            0x22 => "PageDown",
            0x23 => "End",
            0x24 => "Home",
            0x25 => "Left",
            0x26 => "Up",
            0x27 => "Right",
            0x28 => "Down",
            0x2E => "Delete",
            0x6A => "Num*",
            0x6B => "Num+",
            0x6D => "Num-",
            0x6E => "Num.",
            0x6F => "Num/",
            0xA0 => "LShift",
            0xA1 => "RShift",
            0xA2 => "LCtrl",
            0xA3 => "RCtrl",
            0xA4 => "LAlt",
            0xA5 => "RAlt",
            0xBA => ";",
            0xBB => "=",
            0xBC => ",",
            0xBD => "-",
            0xBE => ".",
            0xBF => "/",
            0xC0 => "`",
            0xDB => "[",
            0xDC => "\\",
            0xDD => "]",
            0xDE => "'",
            _ => return None,
        }
        .to_string(),
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Arc;

    #[test]
    fn a_slider_steps_and_stays_inside() {
        let p = NodeProps { min: 0.0, max: 10.0, step: 2.0, ..NodeProps::default() };
        assert_eq!(slider_value(&p, 4.0, 1, None), 6.0);
        assert_eq!(slider_value(&p, 10.0, 1, None), 10.0);
        assert_eq!(slider_value(&p, 0.0, 0, Some(0.49)), 4.0);
    }

    #[test]
    fn a_choice_goes_round_and_a_lists_range_has_spare() {
        let p = NodeProps {
            options: Arc::from([Arc::from("a"), Arc::from("b"), Arc::from("c")]),
            value: 0.0,
            ..NodeProps::default()
        };
        assert_eq!(choice_value(&p, -1), 2.0);
        let l = NodeProps { count: 10_000, item_size: 40.0, ..NodeProps::default() };
        assert_eq!(list_range(&l, 400.0, 480.0, 4), (6, 26));
        // (a short list's range is its view's: grown, its new rows show without waiting for a range event)
        let short = NodeProps { count: 1, item_size: 40.0, ..NodeProps::default() };
        assert_eq!(list_range(&short, 0.0, 200.0, 4), (0, 9));
        let empty = NodeProps { count: 0, ..short };
        assert_eq!(list_range(&empty, 0.0, 200.0, 4), (0, 9));
    }

    #[test]
    fn key_names_are_the_old_uis() {
        assert_eq!(key_name(0x75).as_deref(), Some("F6"));
        assert_eq!(key_name(u16::from(b'A')).as_deref(), Some("A"));
        assert_eq!(key_name(0x61).as_deref(), Some("Num1"));
        assert_eq!(key_name(0x07), None);
    }
}
