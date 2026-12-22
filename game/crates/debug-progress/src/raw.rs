//! Every flag of a slot's save, from `GameData/GameDataList` (its hashes, kinds, reset types and an Enum's values),
//! named from the strings of the game's files ([`Raw::name_from`]). What the extract works from; the pages get the
//! [`crate::Catalog`] made of it.

use std::collections::HashMap;

use content::byml::{Document, Node};

use crate::catalog::Kind;
use crate::hash;

/// GameDataList's reset bits that make a flag temporary: 1 (left when the scene changes, as the guess goes) and 32 (a
/// talk's). A guess from what carries them (a missed song, the room Link is in), not from the game's code: no group sets
/// such a flag.
pub const TEMPORARY: u32 = 1 | 32;

/// The most flags a list may hold (the game's has about 23,000 of a slot's save).
const MOST: usize = 1 << 22;

/// One flag of a slot's save.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RawFlag {
    /// Its hash (a Bool64bitKey's: the placement's 64-bit id).
    pub key: u64,
    /// Its kind.
    pub kind: Kind,
    /// GameDataList's `ResetTypeValue`.
    pub reset: u32,
    /// Its name, once one is found.
    pub name: Option<String>,
    /// An Enum's values' names, in the game's order (none for the other kinds).
    pub values: Vec<String>,
    /// A Bool a new game starts with on (its `DefaultValue`).
    pub starts_on: bool,
}

impl RawFlag {
    /// Kept once set: no reset bit of a scene or a talk ([`TEMPORARY`]).
    #[must_use]
    pub fn kept(&self) -> bool {
        self.reset & TEMPORARY == 0
    }
}

/// Every flag of a slot's save (`SaveFileIndex` 0, `progress.sav`), found by kind and key.
#[derive(Debug, Clone, Default)]
pub struct Raw {
    /// The flags, in the list's order (Bool, Int, Enum, then Bool64bitKey).
    pub flags: Vec<RawFlag>,
    index: HashMap<(Kind, u64), usize>,
    /// How many have a name.
    pub named: usize,
}

/// A number node's value as 64 bits (an Int's sign kept), `None` when it is no whole number.
fn whole(n: &Node) -> Option<u64> {
    Some(match *n {
        Node::Int(v) => i64::from(v) as u64,
        Node::UInt(v) => u64::from(v),
        Node::Int64(v) => v as u64,
        Node::UInt64(v) => v,
        _ => return None,
    })
}

/// The name characters of [`Raw::name_from`]: a letter or `_` first, then digits, `.`, `[` and `]` too.
fn name_char(c: u8, first: bool) -> bool {
    c.is_ascii_alphabetic() || c == b'_' || (!first && (c.is_ascii_digit() || matches!(c, b'.' | b'[' | b']')))
}

impl Raw {
    /// The flags of a slot's save from GameDataList's BYML (either byte order); `None` when it is not one or holds none.
    #[must_use]
    pub fn from_list(bytes: &[u8]) -> Option<Raw> {
        let doc = Document::read(bytes).ok()?;
        let data = doc.root.as_ref()?.get("Data")?;
        let mut raw = Raw::default();
        for kind in Kind::ALL {
            let Some(list) = data.get(kind.list_name()).and_then(Node::as_array) else { continue };
            for e in list {
                let Some(key) = e.get("Hash").and_then(whole) else { continue };
                // (a slot's progress.sav only: the options, the caption and the account are not progress)
                if e.get("SaveFileIndex").and_then(whole) != Some(0) {
                    continue;
                }
                let reset = e.get("ResetTypeValue").and_then(whole).unwrap_or(0) as u32;
                // (a 32-bit kind's hash in its low half, whatever sign its node had)
                let key = if kind == Kind::Bool64 { key } else { key & 0xffff_ffff };
                let values = if kind == Kind::Enum {
                    e.get("RawValues")
                        .and_then(Node::as_array)
                        .map(|v| v.iter().filter_map(|s| s.text().map(str::to_owned)).collect())
                        .unwrap_or_default()
                } else {
                    Vec::new()
                };
                if raw.flags.len() >= MOST {
                    return None;
                }
                raw.index.insert((kind, key), raw.flags.len());
                let starts_on = matches!(e.get("DefaultValue"), Some(Node::Bool(true)));
                raw.flags.push(RawFlag { key, kind, reset, name: None, values, starts_on });
            }
        }
        (!raw.flags.is_empty()).then_some(raw)
    }

    /// The flag of `kind` and `key`.
    #[must_use]
    pub fn find(&self, kind: Kind, key: u64) -> Option<usize> {
        self.index.get(&(kind, key)).copied()
    }

    /// The flag of `kind` named `name` (by its hash: whether a name was found for it or not).
    #[must_use]
    pub fn find_name(&self, kind: Kind, name: &str) -> Option<usize> {
        self.find(kind, u64::from(hash(name.as_bytes())))
    }

    /// Names flag `i` `name` unless it has one: whether it took it.
    pub fn set_name(&mut self, i: usize, name: &str) -> bool {
        match self.flags.get_mut(i) {
            Some(f) if f.name.is_none() && !name.is_empty() => {
                f.name = Some(name.to_owned());
                self.named += 1;
                true
            }
            _ => false,
        }
    }

    /// A 32-bit-keyed flag of any kind named by `s`, when one hashes so: how many took the name. Each one it names is
    /// put in `hits` (named now or before: the file names it).
    fn try_name(&mut self, s: &[u8], hits: &mut Vec<usize>) -> usize {
        let h = u64::from(hash(s));
        let Ok(text) = std::str::from_utf8(s) else { return 0 };
        let mut got = 0;
        for kind in [Kind::Bool, Kind::Int, Kind::Enum] {
            if let Some(i) = self.find(kind, h) {
                got += usize::from(self.set_name(i, text));
                hits.push(i);
            }
        }
        got
    }

    /// The story's chapters are Enums named `Step_<chapter>`, and the chapter's other names begin with it
    /// (`SageOfForest_IsAfter_Step01_Exp`): `Step_` and each of the run's beginnings that ends before an `_`, tried as an
    /// Enum's name.
    fn try_chapter(&mut self, s: &[u8]) -> usize {
        let mut got = 0;
        for k in 4..=s.len().min(96) {
            if k < s.len() && s[k] != b'_' {
                continue;
            }
            let mut name = b"Step_".to_vec();
            name.extend_from_slice(&s[..k]);
            if let Some(i) = self.find(Kind::Enum, u64::from(hash(&name)))
                && let Ok(text) = std::str::from_utf8(&name)
            {
                got += usize::from(self.set_name(i, text));
            }
        }
        got
    }

    /// The names found in a file's bytes: every run of name characters (a letter or `_`, then letters, digits, `_`, `.`,
    /// `[` and `]`, 4 to 95 of them), whole and its parts between `.`, `[` and `]`, hashed and matched to the flags (an
    /// Enum also as `Step_` and each of the run's beginnings, [`try_chapter`](Self::try_chapter)). How many flags got a
    /// name.
    pub fn name_from(&mut self, d: &[u8]) -> usize {
        self.name_from_with(d, &mut Vec::new())
    }

    /// [`Raw::name_from`], and every flag the file names put in `hits` (its index, once each, sorted; `hits` starts
    /// empty): where the game uses it ([`crate::uses`]).
    pub fn name_from_with(&mut self, d: &[u8], hits: &mut Vec<usize>) -> usize {
        let mut got = 0;
        let mut i = 0;
        while i < d.len() {
            if !name_char(d[i], true) {
                i += 1;
                continue;
            }
            let mut j = i + 1;
            while j < d.len() && name_char(d[j], false) {
                j += 1;
            }
            let s = &d[i..j];
            if (4..=95).contains(&s.len()) {
                got += self.try_name(s, hits) + self.try_chapter(s);
                // (its parts: "HavePlayedEvent" and "Dm_Deku_BossIn" of the whole)
                let mut a = 0;
                for k in 0..=s.len() {
                    if k < s.len() && !matches!(s[k], b'.' | b'[' | b']') {
                        continue;
                    }
                    if k - a >= 4 && k - a < s.len() {
                        got += self.try_name(&s[a..k], hits);
                    }
                    a = k + 1;
                }
            }
            i = j;
        }
        hits.sort_unstable();
        hits.dedup();
        got
    }

    /// The index among an Enum flag's values of the value named `name`.
    #[must_use]
    pub fn step(&self, flag: usize, name: &str) -> Option<usize> {
        self.flags.get(flag)?.values.iter().position(|v| v == name)
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use content::byml::Dict;

    /// A Bool entry's "values" in [`list`]: a new game starts with it on.
    pub(crate) const ON: &[&str] = &["on"];

    /// A GameDataList of `entries`: (kind, hash, save file, reset, an Enum's values; a Bool's [`ON`]: it starts on).
    pub(crate) fn list(entries: &[(Kind, u64, i32, i32, &[&str])]) -> Vec<u8> {
        let mut data = Dict::new();
        for kind in Kind::ALL {
            let rows: Vec<Node> = entries
                .iter()
                .filter(|e| e.0 == kind)
                .map(|&(_, h, file, reset, values)| {
                    let mut d = Dict::new();
                    d.insert("Hash", if kind == Kind::Bool64 { Node::UInt64(h) } else { Node::UInt(h as u32) });
                    d.insert("SaveFileIndex", Node::Int(file));
                    d.insert("ResetTypeValue", Node::Int(reset));
                    if kind == Kind::Bool {
                        d.insert("DefaultValue", Node::Bool(values == ON));
                    }
                    if kind == Kind::Enum {
                        d.insert("RawValues", Node::Array(values.iter().map(|v| Node::string(v)).collect()));
                    }
                    Node::Dict(d)
                })
                .collect();
            if !rows.is_empty() {
                data.insert(kind.list_name(), Node::Array(rows));
            }
        }
        let mut root = Dict::new();
        root.insert("Data", Node::Dict(data));
        Document { big_endian: false, version: 7, root: Some(Node::Dict(root)) }.write().unwrap()
    }

    pub(crate) fn h(name: &str) -> u64 {
        u64::from(hash(name.as_bytes()))
    }

    #[test]
    fn a_slots_flags_are_read_and_the_others_left() {
        let bytes = list(&[
            (Kind::Bool, h("ForestTemple_Door"), 0, 0, &[]),
            (Kind::Bool, h("Option.Vibration"), 2, 0, &[]),
            (Kind::Bool, h("FireTemple_FireOn"), 0, 0, ON),
            (Kind::Int, h("PlayerStatus.Life"), 0, 0, &[]),
            (Kind::Enum, h("Step_SageOfForest"), 0, 0, &["NotReady", "Ready", "Complete"]),
            (Kind::Bool64, 0x1122_3344_5566_7788, 0, 1, &[]),
        ]);
        let raw = Raw::from_list(&bytes).unwrap();
        assert_eq!(raw.flags.len(), 5, "the options' flag is not a slot's");
        let e = raw.find(Kind::Enum, h("Step_SageOfForest")).unwrap();
        assert_eq!(raw.flags[e].values, ["NotReady", "Ready", "Complete"]);
        assert_eq!(raw.step(e, "Complete"), Some(2));
        let b = raw.find(Kind::Bool64, 0x1122_3344_5566_7788).unwrap();
        assert!(!raw.flags[b].kept(), "reset bit 1: temporary");
        let on = |n: &str| raw.flags[raw.find(Kind::Bool, h(n)).unwrap()].starts_on;
        assert!(on("FireTemple_FireOn") && !on("ForestTemple_Door"), "what a new game starts with on");
        assert!(Raw::from_list(b"not a list").is_none());
    }

    #[test]
    fn names_come_from_runs_their_parts_and_the_chapters_beginnings() {
        let bytes = list(&[
            (Kind::Bool, h("HavePlayedEvent.Dm_Deku_BossIn"), 0, 0, &[]),
            (Kind::Bool, h("Dm_Deku_BossIn"), 0, 0, &[]),
            (Kind::Enum, h("Step_SageOfForest"), 0, 0, &["NotReady"]),
            (Kind::Int, h("Abc"), 0, 0, &[]),
        ]);
        let mut raw = Raw::from_list(&bytes).unwrap();
        let text = b"\x00\x01HavePlayedEvent.Dm_Deku_BossIn\x00 SageOfForest_IsAfter_Step01_Exp Abc";
        assert_eq!(raw.name_from(text), 3, "the run, its part and the chapter; a 3-letter run is too short");
        let named = |n: &str, k| raw.flags[raw.find(k, h(n)).unwrap()].name.as_deref() == Some(n);
        assert!(named("HavePlayedEvent.Dm_Deku_BossIn", Kind::Bool));
        assert!(named("Dm_Deku_BossIn", Kind::Bool));
        assert!(named("Step_SageOfForest", Kind::Enum));
        assert_eq!(raw.named, 3);
        assert_eq!(raw.name_from(text), 0, "named once");
    }
}
