//! The fake game's data with the content stage's layers over it, made by the game's own code: its rows patches and
//! changed placements applied by `content::patch::apply` to documents made of the test's tables and placements, its
//! packs made by `content::pack::make` from packs made of the test's components (in the specs' file order, each seeing
//! the packs made before it, as the game's merge makes them), and a component read out of them by
//! `content::pack::component`. So what the game refuses (an op on a text, a row it cannot copy, a pack whose line
//! fails) is refused here too, in the same way.
//!
//! The test's data is JSON, the game's BYML: a value is made of it as the game makes one of a patch's untyped JSON
//! value (a whole number an int, past 2^31 an int64, past 2^63 a uint64; a fraction a 32-bit float; a list an array; an
//! object a dictionary), and read back the same way. So a field the game keeps as another type (a uint, a double) is
//! treated as that convention's here: a `$mul` clamps to an int's range, a fraction set into an int is refused.

use std::collections::BTreeMap;

use content::byml::{Dict, Document, Node};
use serde_json::Value as J;

/// A component's reference without its `Ref` (`LifeRef` and `Life` name one component).
fn ref_stem(name: &str) -> &str {
    name.strip_suffix("Ref").filter(|s| !s.is_empty()).unwrap_or(name)
}

/// A placement's id or a patch's hash as a number (`00000000000000a1`, `0x00000000000000a1`).
fn hash_of(text: &str) -> Option<u64> {
    let t = text.strip_prefix("0x").unwrap_or(text);
    u64::from_str_radix(t, 16).ok()
}

/// A BYML value of a JSON one, as the game reads a patch's untyped value.
pub fn node_of(j: &J) -> Node {
    match j {
        J::Null => Node::Null,
        J::Bool(b) => Node::Bool(*b),
        J::Number(n) => {
            if let Some(i) = n.as_i64() {
                i32::try_from(i).map_or(Node::Int64(i), Node::Int)
            } else if let Some(u) = n.as_u64() {
                Node::UInt64(u)
            } else {
                Node::Float(n.as_f64().unwrap_or_default() as f32)
            }
        }
        J::String(s) => Node::string(s),
        J::Array(a) => Node::Array(a.iter().map(node_of).collect()),
        J::Object(o) => {
            let mut d = Dict::new();
            for (k, v) in o {
                d.insert(k.as_bytes(), node_of(v));
            }
            Node::Dict(d)
        }
    }
}

/// The JSON of a BYML value (a float its shortest decimal; a hash map's keys their numbers).
pub fn json_of(n: &Node) -> J {
    let text = |b: &[u8]| J::String(String::from_utf8_lossy(b).into_owned());
    match n {
        Node::String(b) | Node::Binary(b) => text(b),
        Node::Array(a) => J::Array(a.iter().map(json_of).collect()),
        Node::Dict(d) => {
            J::Object(d.iter().map(|(k, v)| (String::from_utf8_lossy(k).into_owned(), json_of(v))).collect())
        }
        Node::Hash32(h) | Node::Hash64(h) => J::Object(h.iter().map(|(k, v)| (k.to_string(), json_of(v))).collect()),
        Node::Bool(b) => J::Bool(*b),
        Node::Int(i) => J::from(*i),
        Node::UInt(u) => J::from(*u),
        Node::Int64(i) => J::from(*i),
        Node::UInt64(u) => J::from(*u),
        Node::Float(f) => {
            format!("{f}").parse::<f64>().ok().and_then(serde_json::Number::from_f64).map_or(J::Null, J::Number)
        }
        Node::Double(d) => serde_json::Number::from_f64(*d).map_or(J::Null, J::Number),
        Node::Null => J::Null,
    }
}

/// A placement as a change left it (`a`: its `Gyaml` and `Dynamic` after the patches), when the change changed it: the
/// test's row with only the fields that changed put in, every other field (and a parameter no op touched) as given.
fn changed(row: &J, a: &Node) -> Option<J> {
    // (what changed, found first: a row nothing changed is not copied)
    let actor = a.get("Gyaml").filter(|g| node_of(row.get("actor").unwrap_or(&J::Null)) != **g);
    let before = row.get("params").and_then(J::as_object);
    let after = a.get("Dynamic").and_then(Node::as_dict);
    let set: Vec<(String, &Node)> = after
        .into_iter()
        .flat_map(Dict::iter)
        .map(|(k, v)| (String::from_utf8_lossy(k).into_owned(), v))
        .filter(|(k, v)| before.and_then(|b| b.get(k)).map(node_of).as_ref() != Some(*v))
        .collect();
    let gone: Vec<&String> = before
        .into_iter()
        .flat_map(|b| b.keys())
        .filter(|k| after.is_none_or(|d| d.get(k.as_bytes()).is_none()))
        .collect();
    if actor.is_none() && set.is_empty() && gone.is_empty() {
        return None;
    }
    let mut out = row.clone();
    if let Some(actor) = actor {
        out["actor"] = json_of(actor);
    }
    if !set.is_empty() && !out.get("params").is_some_and(J::is_object) {
        out["params"] = J::Object(serde_json::Map::new());
    }
    for (k, v) in set {
        out["params"][&k] = json_of(v);
    }
    if let Some(p) = out.get_mut("params").and_then(J::as_object_mut) {
        for k in gone {
            p.remove(k);
        }
    }
    Some(out)
}

fn file(root: Node) -> Option<Vec<u8>> {
    Document { big_endian: false, version: 7, root: Some(root) }.write().ok()
}

/// An actor's pack as the test's components make it: its ActorParam naming each component (`<stem>Ref`) by its member.
fn pack_of(actor: &str, components: &BTreeMap<String, J>) -> Option<Vec<u8>> {
    let mut refs = Dict::new();
    let mut members: Vec<(String, Vec<u8>)> = Vec::new();
    // (a component no file can be, a number or a text, is left out: the test's reads see it as given, `component`)
    for (name, c) in components.iter().filter(|(_, c)| c.is_object() || c.is_array()) {
        let stem = ref_stem(name);
        let member = format!("Component/{stem}/{actor}.game__component__{stem}.bgyml");
        refs.insert(format!("{stem}Ref").into_bytes(), Node::string(&format!("?{member}")));
        members.push((member, file(node_of(c))?));
    }
    let mut root = Dict::new();
    root.insert("Components", Node::Dict(refs));
    members.push((format!("Actor/{actor}.engine__actor__ActorParam.bgyml"), file(Node::Dict(root))?));
    let list: Vec<(&str, &[u8])> = members.iter().map(|(n, b)| (n.as_str(), b.as_slice())).collect();
    content::sarc::build(&list)
}

/// An output file's bytes, as the content stage writes it (a text as it is, JSON as its text).
fn bytes_of(v: &J) -> Vec<u8> {
    match v {
        J::String(s) => s.clone().into_bytes(),
        v => serde_json::to_vec(v).unwrap_or_default(),
    }
}

/// The game's data with the layers over it: the tables and placements the content stage changed (the others are the
/// test's as they are), and the packs it made.
#[derive(Default)]
pub struct Layered {
    /// The tables a rows patch changed, whole.
    pub tables: BTreeMap<String, Vec<J>>,
    /// The placements a change changed, by map and index among its rows: each the test's with only the fields the
    /// change changed (its actor, a parameter) put in.
    pub placements: BTreeMap<String, BTreeMap<usize, J>>,
    /// The packs the content stage made (a game actor's changed in place among them), by actor.
    packs: BTreeMap<String, Vec<u8>>,
}

impl Layered {
    /// The layers of `outputs` (`game.content.outputs`) over the test's tables, placements (by map) and components
    /// (by actor).
    pub fn of(
        outputs: &J,
        tables: &BTreeMap<String, Vec<J>>,
        placements: &BTreeMap<String, Vec<J>>,
        components: &BTreeMap<String, BTreeMap<String, J>>,
    ) -> Self {
        let mut l = Layered::default();
        let Some(files) = outputs.as_object() else { return l };
        // (in the file order, as the loader lists them)
        let mut paths: Vec<&String> = files.keys().collect();
        paths.sort();
        let patch = |p: &str| content::patch::Patch::parse(&bytes_of(&files[p])).ok();
        // rows: each table's patch applied to it, as the game's merge applies a target's patches
        for p in paths.iter().filter(|p| p.starts_with("patches/rows-")) {
            let Some(table) = p.strip_prefix("patches/rows-").and_then(|t| t.strip_suffix(".json")) else { continue };
            let (Some(rows), Some(patch)) = (l.tables.get(table).or_else(|| tables.get(table)), patch(p)) else {
                continue;
            };
            let mut doc =
                Document { big_endian: false, version: 7, root: Some(Node::Array(rows.iter().map(node_of).collect())) };
            content::patch::apply(&mut doc, &[content::patch::PatchUse { patch: &patch, layer: 1 }]);
            let rows = doc.root.as_ref().and_then(Node::as_array).map(|a| a.iter().map(json_of).collect());
            l.tables.insert(table.to_owned(), rows.unwrap_or_default());
        }
        // placements: each file's changes, applied to the test's placements of that file (a map's rows naming it)
        let mut by_file: BTreeMap<String, Vec<content::patch::Patch>> = BTreeMap::new();
        for p in paths.iter().filter(|p| p.starts_with("patches/change-")) {
            if let Some(patch) = patch(p) {
                by_file.entry(patch.target.clone()).or_default().push(patch);
            }
        }
        for (target, patches) in &by_file {
            let at: Vec<(&String, usize)> = placements
                .iter()
                .flat_map(|(map, rows)| {
                    rows.iter()
                        .enumerate()
                        .filter(|(_, r)| r.get("file").and_then(J::as_str) == Some(target))
                        .map(move |(i, _)| (map, i))
                })
                .collect();
            let actors = at
                .iter()
                .map(|(map, i)| {
                    let r = &placements[*map][*i];
                    let mut d = Dict::new();
                    d.insert(
                        "Hash",
                        Node::UInt64(r.get("id").and_then(J::as_str).and_then(hash_of).unwrap_or_default()),
                    );
                    d.insert("Gyaml", node_of(r.get("actor").unwrap_or(&J::Null)));
                    d.insert("Dynamic", node_of(r.get("params").unwrap_or(&J::Object(serde_json::Map::new()))));
                    Node::Dict(d)
                })
                .collect();
            let mut root = Dict::new();
            root.insert("Actors", Node::Array(actors));
            let mut doc = Document { big_endian: false, version: 7, root: Some(Node::Dict(root)) };
            let uses: Vec<_> = patches.iter().map(|patch| content::patch::PatchUse { patch, layer: 1 }).collect();
            content::patch::apply(&mut doc, &uses);
            let Some(made) = doc.root.as_ref().and_then(|r| r.get("Actors")).and_then(Node::as_array) else { continue };
            for ((map, i), a) in at.iter().zip(made) {
                if let Some(row) = changed(&placements[*map][*i], a) {
                    l.placements.entry((*map).clone()).or_default().insert(*i, row);
                }
            }
        }
        // packs: each spec made over the pack served for the actor it copies, as the game's merge makes them; a pack
        // the game would not make is not served (a game actor's own is, as it was)
        for p in paths.iter().filter(|p| p.starts_with("packs/") && p.ends_with(".txt")) {
            let spec = bytes_of(&files[p.as_str()]);
            let Some((name, from)) = content::pack::names(&spec) else { continue };
            let made = {
                let packs = &l.packs;
                // (the pack served for an actor: the one made before, else the test's components')
                let served = |a: &str| packs.get(a).cloned().or_else(|| components.get(a).and_then(|c| pack_of(a, c)));
                let Some(base) = served(&from) else { continue };
                let mut read = |rel: &str| -> Option<Vec<u8>> {
                    if let Some(actor) = rel.strip_prefix("pack:") {
                        return served(actor);
                    }
                    if rel.contains(':') {
                        return None;
                    }
                    files.get(rel).map(bytes_of)
                };
                content::pack::make(&base, &spec, &mut read)
            };
            match made {
                Ok(pack) => {
                    l.packs.insert(name, pack);
                }
                Err(e) => {
                    host_sys::log::warn(&format!("mods: content.read: the pack of {name} would not be made: {e}"))
                }
            }
        }
        l
    }

    /// An actor's component: as the game reads it from the pack the content stage made of the actor, else as the
    /// test gave it (`components`, by its reference with or without `Ref`, as a pack is read). `None`: no such actor
    /// or component, or one taken away.
    pub fn component(&self, components: &BTreeMap<String, BTreeMap<String, J>>, actor: &str, name: &str) -> Option<J> {
        let Some(pack) = self.packs.get(actor) else {
            let given = components.get(actor)?;
            // (its exact key first, as main read it; then one of the same stem, with or without `Ref`)
            let found =
                given.get(name).or_else(|| given.iter().find(|(k, _)| ref_stem(k) == ref_stem(name)).map(|(_, c)| c));
            return found.cloned();
        };
        let (doc, _) = content::pack::component(pack, actor, name).ok()?;
        doc.root.as_ref().map(json_of)
    }
}

#[cfg(test)]
mod tests {
    use super::{json_of, node_of};
    use serde_json::json;

    /// The test's JSON made BYML as the game reads a patch's untyped value, and read back as it was.
    #[test]
    fn values_as_the_game_makes_them_of_json() {
        let j = json!({ "i": 3, "big": 3_000_000_000_i64, "f": 0.1, "s": "x", "l": [true, null], "o": {} });
        assert_eq!(json_of(&node_of(&j)), j);
        assert!(matches!(node_of(&json!(7)), content::byml::Node::Int(7)));
        assert!(matches!(node_of(&json!(1.5)), content::byml::Node::Float(_)));
        assert!(matches!(node_of(&json!(3_000_000_000_i64)), content::byml::Node::Int64(_)));
    }
}
