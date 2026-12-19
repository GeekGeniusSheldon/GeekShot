//! `game.flags.evaluate`, `enumValue`, `enumValues` and `enumArray`: the game's BoolExp flags and its enums' value
//! names, from the player's `GameDataList` (its last `GameData/GameDataList.Product.<n>.byml.zs`, as the loader finds
//! it), read once and kept. The rules are worked out by [`game_core::flag_exp`]; the flags' values are read as
//! `flags.get` reads them.
//!
//! **Read off the frame.** Decoding the list takes about 11 ms (1.4 MB), more than a mod's frame budget, so the game
//! reads it on a thread of its own, started by [`warm`] at the first frames (long before play): until it is in, the
//! reads answer [`Lookup::Loading`]. The fake game (`host_sys::FAKE`) reads it at the call, as its tests expect.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, PoisonError};

use content::byml::{Document, Node};
use game_core::flag_exp::{Op, Table};

/// The decoded list's bytes, at most (the game's is 1.4 MB).
const LIST_MAX: usize = 16 << 20;

/// The real game's table, kept with the file's path and size it was read from.
type Kept = Option<(String, u64, Option<Arc<Table>>)>;
/// The fake game's table, kept with the decoded bytes it was read from.
type FakeKept = Option<(Vec<u8>, Option<Arc<Table>>)>;

/// The real game's table.
static KEPT: Mutex<Kept> = Mutex::new(None);
thread_local! {
    /// The fake game's table, keyed by the decoded bytes rather than the file's path or size.
    static FAKE_KEPT: std::cell::RefCell<FakeKept> = const { std::cell::RefCell::new(None) };
}
/// The game's reading thread was started.
static STARTED: AtomicBool = AtomicBool::new(false);

/// What a read finds.
pub(crate) enum Lookup {
    /// The table.
    Ready(Arc<Table>),
    /// Still being read (the game's first frames): answer "not known now".
    Loading,
    /// The game has no list this reader can read.
    Missing,
}

/// The player's `GameDataList`'s path, `None` when the RomFS has none.
fn list_path() -> Option<String> {
    host_sys::romfs::list("GameData")?
        .into_iter()
        .filter(|e| {
            !e.is_dir
                && e.name.starts_with("GameDataList.Product.")
                && e.name.ends_with(".byml.zs")
                && e.name.len() < 100
        })
        .map(|e| e.name)
        // (the loader's rule: the last by name)
        .max()
        .map(|n| format!("GameData/{n}"))
}

/// The list read and kept, by its path and size.
fn load(path: String, size: u64) -> Option<Arc<Table>> {
    let t = host_sys::romfs::read_zs(&path, LIST_MAX).and_then(|b| decode(&b));
    if t.is_none() {
        host_sys::log::warn(&format!("flags: {path} could not be read: flags.evaluate and enumValue answer nothing"));
    }
    *KEPT.lock().unwrap_or_else(PoisonError::into_inner) = Some((path, size, t.clone()));
    t
}

fn decode(bytes: &[u8]) -> Option<Arc<Table>> {
    Document::read(bytes).ok().and_then(|d| d.root.as_ref().and_then(read_table)).map(Arc::new)
}

/// Starts reading the game's list on a thread of its own, once (the game; nothing in the fake game).
pub(crate) fn warm() {
    if host_sys::FAKE || STARTED.swap(true, Ordering::AcqRel) {
        return;
    }
    let spawned = std::thread::Builder::new().name("flags-list".into()).spawn(|| {
        // (the host's RomFS index serves any thread)
        if let Some(path) = list_path()
            && let Some(size) = host_sys::romfs::stat(&path)
        {
            load(path, size);
        } else {
            *KEPT.lock().unwrap_or_else(PoisonError::into_inner) = Some((String::new(), 0, None));
        }
    });
    if spawned.is_err() {
        // (no thread: read at the first call instead)
        STARTED.store(false, Ordering::Release);
    }
}

/// The table now.
pub(crate) fn table() -> Lookup {
    if !host_sys::FAKE {
        // (the game's list never changes while it runs: what the thread read is the answer)
        return match KEPT.lock().unwrap_or_else(PoisonError::into_inner).as_ref() {
            Some((_, _, Some(t))) => Lookup::Ready(Arc::clone(t)),
            Some((_, _, None)) => Lookup::Missing,
            None if STARTED.load(Ordering::Acquire) => Lookup::Loading,
            None => {
                warm();
                Lookup::Loading
            }
        };
    }
    let Some(path) = list_path() else { return Lookup::Missing };
    let Some(bytes) = host_sys::romfs::read_zs(&path, LIST_MAX) else { return Lookup::Missing };
    FAKE_KEPT.with(|kept| {
        let mut kept = kept.borrow_mut();
        if let Some((old, t)) = kept.as_ref()
            && *old == bytes
        {
            return t.clone().map_or(Lookup::Missing, Lookup::Ready);
        }
        let t = decode(&bytes);
        if t.is_none() {
            host_sys::log::warn(&format!(
                "flags: {path} could not be read: flags.evaluate and enumValue answer nothing"
            ));
        }
        *kept = Some((bytes, t.clone()));
        t.map_or(Lookup::Missing, Lookup::Ready)
    })
}

/// The tables of a `GameDataList` document: `Data.BoolExp` (`{ Hash, Values: [[op, operand, index?]...] }`), and
/// `Data.Enum` and `Data.EnumArray` (`{ Hash, Values: [hash...], RawValues: [name...] }`).
pub(crate) fn read_table(root: &Node) -> Option<Table> {
    let data = root.get("Data")?;
    let mut t = Table::default();
    for e in data.get("BoolExp")?.as_array()? {
        let Some(hash) = e.get("Hash").and_then(word) else { continue };
        let Some(values) = e.get("Values").and_then(Node::as_array) else { continue };
        let ops = values
            .iter()
            .map(|v| {
                let v = v.as_array()?;
                let at = |i: usize| v.get(i).map_or(Some(0), word);
                Some(Op { code: word(v.first()?)?, operand: at(1)?, extra: at(2)? })
            })
            .collect::<Option<Vec<_>>>();
        // (an entry this reader cannot read is left out: it answers nothing)
        if let Some(ops) = ops {
            t.add_exp(hash, ops);
        }
    }
    for (key, array) in [("Enum", false), ("EnumArray", true)] {
        for e in data.get(key).and_then(Node::as_array).map_or(&[][..], Vec::as_slice) {
            let Some(hash) = e.get("Hash").and_then(word) else { continue };
            let (Some(values), Some(names)) =
                (e.get("Values").and_then(Node::as_array), e.get("RawValues").and_then(Node::as_array))
            else {
                continue;
            };
            let pairs = values
                .iter()
                .zip(names)
                .filter_map(|(v, n)| match n {
                    Node::String(s) => Some((word(v)?, String::from_utf8_lossy(s).into_owned())),
                    _ => None,
                })
                .collect();
            if array {
                t.add_enum_array(hash, pairs);
            } else {
                t.add_enum(hash, pairs);
            }
        }
    }
    Some(t)
}

/// A whole number as a 32-bit word (the hashes are unsigned, a rule's numbers signed).
fn word(n: &Node) -> Option<u32> {
    let f = n.as_f64()?;
    (f.fract() == 0.0 && f >= f64::from(i32::MIN) && f <= f64::from(u32::MAX)).then_some(f as i64 as u32)
}

#[cfg(test)]
mod tests {
    use super::*;
    use content::byml::Dict;
    use game_core::flags::FlagKind;

    fn dict(entries: Vec<(&str, Node)>) -> Node {
        let mut d = Dict::new();
        for (k, v) in entries {
            d.insert(k, v);
        }
        Node::Dict(d)
    }

    fn uints(v: &[u32]) -> Node {
        Node::Array(v.iter().map(|&n| Node::UInt(n)).collect())
    }

    /// A GameDataList with one enum (`Step`: A, B, C) and two rules: `Step == B`, and `Step at or after B and not
    /// the Bool 9`.
    fn list(names: [&str; 3]) -> Vec<u8> {
        let step = game_core::flags::hash(b"Step");
        let [a, b, c] = names.map(|n| game_core::flags::hash(n.as_bytes()));
        let names = Node::Array(names.iter().map(|n| Node::String(n.as_bytes().to_vec())).collect());
        let exp = |hash: u32, ops: &[&[u32]]| {
            dict(vec![("Hash", Node::UInt(hash)), ("Values", Node::Array(ops.iter().map(|o| uints(o)).collect()))])
        };
        let root = dict(vec![(
            "Data",
            dict(vec![
                (
                    "BoolExp",
                    Node::Array(vec![
                        exp(1, &[&[1, step], &[2, b]]),
                        exp(2, &[&[12, step], &[2, b], &[0, 9], &[5], &[3]]),
                    ]),
                ),
                (
                    "Enum",
                    Node::Array(vec![dict(vec![
                        ("Hash", Node::UInt(step)),
                        ("RawValues", names),
                        ("Values", uints(&[a, b, c])),
                    ])]),
                ),
            ]),
        )]);
        Document { big_endian: false, version: 7, root: Some(root) }.write().unwrap()
    }

    #[test]
    fn the_players_list_is_read_and_kept() {
        host_sys::fake::reset();
        assert!(matches!(table(), Lookup::Missing), "no list, no table");
        // (the fake RomFS's .zs files are kept decoded)
        host_sys::fake::put_romfs("GameData/GameDataList.Product.100.byml.zs", b"not a byml");
        host_sys::fake::put_romfs("GameData/GameDataList.Product.110.byml.zs", &list(["A", "B", "C"]));
        let Lookup::Ready(t) = table() else { panic!("the last list by name is read") };
        let step = game_core::flags::hash(b"Step");
        let [a, b, c] = [b"A", b"B", b"C"].map(|n| game_core::flags::hash(n));
        assert_eq!(t.enum_values(step).unwrap().collect::<Vec<_>>(), ["A", "B", "C"]);
        assert_eq!(t.enum_name(step, c), Some("C"));
        let at = |v: u32, nine: i64| {
            move |k: FlagKind, h: u32| match k {
                FlagKind::Enum if h == step => Some(i64::from(v)),
                FlagKind::Bool if h == 9 => Some(nine),
                _ => None,
            }
        };
        assert_eq!(t.evaluate(1, &mut at(b, 0)), Some(true));
        assert_eq!(t.evaluate(1, &mut at(a, 0)), Some(false));
        assert_eq!(t.evaluate(2, &mut at(c, 0)), Some(true));
        assert_eq!(t.evaluate(2, &mut at(c, 1)), Some(false));
        assert_eq!(t.evaluate(2, &mut at(a, 0)), Some(false));
        assert!(matches!(table(), Lookup::Ready(k) if Arc::ptr_eq(&t, &k)), "kept, not read again");
    }

    #[test]
    fn fake_lists_with_equal_lengths_do_not_share_the_wrong_table() {
        let path = "GameData/GameDataList.Product.0.byml.zs";
        let first = list(["A", "B", "C"]);
        let second = list(["D", "E", "F"]);
        assert_eq!(first.len(), second.len());
        let step = game_core::flags::hash(b"Step");
        host_sys::fake::reset();
        host_sys::fake::put_romfs(path, &first);
        assert!(
            matches!(table(), Lookup::Ready(t) if t.enum_values(step).unwrap().collect::<Vec<_>>() == ["A", "B", "C"])
        );
        host_sys::fake::put_romfs(path, &second);
        assert!(
            matches!(table(), Lookup::Ready(t) if t.enum_values(step).unwrap().collect::<Vec<_>>() == ["D", "E", "F"])
        );
        std::thread::spawn(move || {
            host_sys::fake::put_romfs(path, &first);
            assert!(matches!(table(), Lookup::Ready(t) if t.enum_values(step).unwrap().collect::<Vec<_>>() == ["A", "B", "C"]));
        }).join().unwrap();
        assert!(
            matches!(table(), Lookup::Ready(t) if t.enum_values(step).unwrap().collect::<Vec<_>>() == ["D", "E", "F"])
        );
    }
}
