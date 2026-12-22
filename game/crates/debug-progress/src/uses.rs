//! Where the game uses each flag, from its own files: a room's or an area's logic (`Logic/*.ainb`: a node that sets
//! the flag, and what drives it, or one that reads it) and the event flows that name it (`Event/EventFlow`: a
//! cutscene's, a talk's). A place is a file's name without its folder, its version and its prefab's suffix
//! (`ForestTemple_Level_Room_12`, `Dm_ForestTemple_0010`, `Npc_Hylia_003_Adult`); the pages make rooms, cutscenes and
//! talks of them. A flag's home is where it is set (in its own area first), else a room of its area that reads it,
//! else where a flow names it, else where it is read.

use std::collections::HashMap;

use serde_json::Value;

use crate::catalog::Kind;
use crate::raw::Raw;

/// A use of a flag at a place.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Use {
    /// The place, in [`Uses::places`].
    pub place: usize,
    /// A logic node sets it (else it reads it, or a flow names it).
    pub set: bool,
    /// What drives the node that sets it: an actor's logic and its actor (`ActorLogicTreasureBox`,
    /// `HoldActorObserverBySensorHitInfo(Player)`), a logic module (`Gimmick_TreasureBoxAppear_Any_Magic`), or the node
    /// it is ("" when it reads it, or a flow names it).
    pub by: String,
    /// It is a flow's (a cutscene's, a talk's), not a logic file's.
    pub flow: bool,
}

/// Every place, and each raw flag's uses (by its index in [`Raw::flags`]).
#[derive(Debug, Clone, Default)]
pub struct Uses {
    /// The places, each its file's name ([`place_of`]), in the order they were met.
    pub places: Vec<String>,
    place_of: HashMap<String, usize>,
    /// The places that are event flows, in [`Uses::places`] (in the order met).
    pub flows: Vec<usize>,
    /// Each raw flag's uses, by its index in [`Raw::flags`].
    pub of: HashMap<usize, Vec<Use>>,
}

/// The most nodes a set's driver is looked for up its `IsDrive` inputs.
const DRIVE_DEPTH: usize = 6;

/// A file's place: its name without its folder and what follows its first `.` (`.110.bfevfl.zs`,
/// `.logic.module.ainb`), and a prefab's `_Prefab_<hex>`. A logic file that is no room's is one of a prefab's copies,
/// each with a hash of its own (`GerudoFortress_Common_Level_CarpenterSet_01_7087`): one place for them all, without
/// the hash and the `Common` and `Level` between (`GerudoFortress_CarpenterSet_01`); a numbered area's or field's
/// `Level` stays (`HyruleField_Level_Area_03`, as the pages name it an area).
#[must_use]
pub fn place_of(rel: &str) -> String {
    let name = rel.rsplit('/').next().unwrap_or(rel);
    let stem = name.split('.').next().unwrap_or(name);
    let stem = match stem.rfind("_Prefab_") {
        Some(at) if stem[at + 8..].bytes().all(|c| c.is_ascii_hexdigit()) => &stem[..at],
        _ => stem,
    };
    if !rel.ends_with(".ainb") || stem.contains("_Room_") {
        return stem.to_owned();
    }
    let stem = match stem.rfind('_') {
        Some(at) if stem.len() - at == 5 && stem[at + 1..].bytes().all(|c| c.is_ascii_hexdigit()) => &stem[..at],
        _ => stem,
    };
    let parts: Vec<&str> = stem.split('_').collect();
    // (but a numbered area's or field's `Level`, which the pages know it by: `HyruleField_Level_Area_03`)
    let kept: Vec<&str> = parts
        .iter()
        .enumerate()
        .filter(|&(i, p)| {
            i == 0
                || match *p {
                    "Common" => false,
                    "Level" => matches!(parts.get(i + 1), Some(&("Area" | "Field"))),
                    _ => true,
                }
        })
        .map(|(_, p)| *p)
        .collect();
    kept.join("_")
}

/// Whether place `p` is of `area` (its name begins with it, then `_`).
fn of_area(p: &str, area: &str) -> bool {
    !area.is_empty() && p.len() > area.len() && p.starts_with(area) && p.as_bytes()[area.len()] == b'_'
}

/// The place most of `uses` are at (the first of those met).
fn most(uses: &[&Use]) -> Option<usize> {
    let mut count: HashMap<usize, usize> = HashMap::new();
    for u in uses {
        *count.entry(u.place).or_default() += 1;
    }
    let top = count.values().copied().max()?;
    uses.iter().find(|u| count[&u.place] == top).map(|u| u.place)
}

/// A logic module's name without its instance's suffix and `.logic.module` (`Gimmick_FocusOnGimmick_Basic_ff0d.logic
/// .module`: `Gimmick_FocusOnGimmick_Basic`).
fn module_name(name: &str) -> String {
    let stem = name.split('.').next().unwrap_or(name);
    match stem.rfind('_') {
        Some(at) if at + 1 < stem.len() && stem[at + 1..].bytes().all(|c| c.is_ascii_hexdigit()) => {
            stem[..at].to_owned()
        }
        _ => stem.to_owned(),
    }
}

/// A node's actor, when one of its inputs or parameters names it (`ActorName`).
fn actor_of(n: &Value) -> Option<&str> {
    ["inputs", "params"].iter().filter_map(|k| n.get(*k)?.as_array()).flatten().find_map(|i| {
        let name = i.get("name")?.as_str()?;
        let v = i.get("value")?.as_str()?;
        (matches!(name, "ActorName" | "Actor" | "TargetActorName") && !v.is_empty()).then_some(v)
    })
}

/// What drives node `n` (up its `IsDrive` inputs): the first actor's logic, a logic module, or a check that is not a
/// flag's; else the last node reached.
fn driver(nodes: &[Value], n: &Value, depth: usize) -> String {
    let from = n
        .get("inputs")
        .and_then(Value::as_array)
        .into_iter()
        .flatten()
        .find_map(|i| (i.get("name")?.as_str()? == "IsDrive").then(|| i.get("from")?.as_i64()).flatten());
    let Some(m) = from.and_then(|f| usize::try_from(f).ok()).and_then(|f| nodes.get(f)) else {
        return String::new();
    };
    let name = m.get("name").and_then(Value::as_str).unwrap_or_default();
    if name.ends_with(".logic.module") {
        return module_name(name);
    }
    if name.starts_with("ActorLogic") || (name.starts_with("Hold") && !name.contains("GameData")) {
        return match actor_of(m) {
            Some(a) => format!("{name}({a})"),
            None => name.to_owned(),
        };
    }
    if depth + 1 >= DRIVE_DEPTH {
        return name.to_owned();
    }
    let up = driver(nodes, m, depth + 1);
    if up.is_empty() { name.to_owned() } else { up }
}

/// Whether a logic node that names a flag sets it (`TriggerGameDataSetBoolTrue`, `TriggerGameDataSetIntSum`), not
/// only reads it (`HoldGameDataGetBoolSimple`).
fn sets(node: &str) -> bool {
    node.starts_with("Trigger") && node.contains("GameData") && !node.contains("Get")
}

impl Uses {
    fn place(&mut self, key: String) -> usize {
        if let Some(&p) = self.place_of.get(&key) {
            return p;
        }
        let p = self.places.len();
        self.places.push(key.clone());
        self.place_of.insert(key, p);
        p
    }

    fn add(&mut self, flag: usize, u: Use) {
        let list = self.of.entry(flag).or_default();
        if !list.contains(&u) {
            list.push(u);
        }
    }

    /// A file read: a logic file's nodes that set or read a flag (`.ainb`), else the flags it names (`named`, from
    /// [`Raw::name_from_with`]: an event flow's). Whether it was understood: a logic file the extract cannot read, or a
    /// flow that is none, says nothing of where its flags are used, and is not to pass for one that uses none.
    #[must_use]
    pub fn file(&mut self, raw: &Raw, rel: &str, bytes: &[u8], named: &[usize]) -> bool {
        if rel.contains(".bfevfl") && !content::evfl::is_flow(bytes) {
            return false;
        }
        let place = self.place(place_of(rel));
        if !rel.ends_with(".ainb") {
            if !self.flows.contains(&place) {
                self.flows.push(place);
            }
            for &i in named {
                self.add(i, Use { place, set: false, by: String::new(), flow: true });
            }
            return true;
        }
        let Some(json) = content::ainb::Ainb::read(bytes).ok().and_then(|a| a.to_json()) else { return false };
        let Ok(v) = serde_json::from_str::<Value>(&json) else { return false };
        let Some(nodes) = v.get("nodes").and_then(Value::as_array) else { return false };
        for n in nodes {
            let node = n.get("name").and_then(Value::as_str).unwrap_or_default();
            let names = ["inputs", "params"].iter().filter_map(|k| n.get(*k)?.as_array()).flatten().filter_map(|i| {
                i.get("name")?.as_str()?.starts_with("GameDataName").then(|| i.get("value")?.as_str()).flatten()
            });
            for name in names {
                let h = u64::from(crate::hash(name.as_bytes()));
                let Some(flag) = [Kind::Bool, Kind::Int, Kind::Enum].iter().find_map(|&k| raw.find(k, h)) else {
                    continue;
                };
                let set = sets(node);
                let by = if set { driver(nodes, n, 0) } else { String::new() };
                self.add(flag, Use { place, set, by, flow: false });
            }
        }
        true
    }

    /// Raw flag `i`'s home, `area` the first part of its name (`ForestTemple`): where a logic node sets it (of its
    /// area's places first; the place most of those sets are at), else a room of its area that reads it, else where a
    /// flow names it (a cutscene's, `Dm`, before a talk's, `Npc`, before another's), else where it is read most; with
    /// what sets it there, and its other places (four at most).
    #[must_use]
    pub fn home(&self, i: usize, area: &str) -> Option<(usize, String, Vec<usize>)> {
        let list = self.of.get(&i)?;
        let place = |u: &Use| self.places[u.place].as_str();
        let sets: Vec<&Use> = list.iter().filter(|u| u.set).collect();
        let own: Vec<&Use> = sets.iter().copied().filter(|u| of_area(place(u), area)).collect();
        let rooms: Vec<&Use> =
            list.iter().filter(|u| !u.flow && of_area(place(u), area) && place(u).contains("_Room_")).collect();
        let flows: Vec<&Use> = list.iter().filter(|u| u.flow).collect();
        let home = if !sets.is_empty() {
            most(if own.is_empty() { &sets } else { &own })?
        } else if !rooms.is_empty() {
            most(&rooms)?
        } else if let Some(f) = flows.iter().min_by_key(|u| {
            let p = place(u);
            if p.starts_with("Dm") {
                0
            } else if p.get(..4).is_some_and(|s| s.eq_ignore_ascii_case("npc_")) {
                1
            } else {
                2
            }
        }) {
            f.place
        } else {
            most(&list.iter().collect::<Vec<_>>())?
        };
        let by = sets.iter().filter(|u| u.place == home).map(|u| u.by.as_str()).find(|b| !b.is_empty()).unwrap_or("");
        let mut also: Vec<usize> = Vec::new();
        for u in list {
            if u.place != home && !also.contains(&u.place) && also.len() < 4 {
                also.push(u.place);
            }
        }
        Some((home, by.to_owned(), also))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_place_is_the_file_without_its_folder_version_and_prefab() {
        assert_eq!(
            place_of("Logic/ForestTemple_Level_Room_12_Prefab_5266.logic.module.ainb"),
            "ForestTemple_Level_Room_12"
        );
        assert_eq!(place_of("Event/EventFlow/Dm_HrlCastle_0020.110.bfevfl.zs"), "Dm_HrlCastle_0020");
        assert_eq!(place_of("Event/EventFlow/Npc_Hylia_003_Adult.bfevfl.zs"), "Npc_Hylia_003_Adult");
        assert_eq!(place_of("Logic/KokiriForest_Prefab_Shop.ainb"), "KokiriForest_Prefab_Shop", "not a hex suffix");
        assert_eq!(
            place_of("Logic/GerudoFortress_Common_Level_CarpenterSet_01_7087_Prefab_aa01.logic.module.ainb"),
            "GerudoFortress_CarpenterSet_01",
            "a prefab's copies: one place"
        );
        assert_eq!(place_of("Logic/GerudoFortress_Level_Room_02_5d06.ainb"), "GerudoFortress_Level_Room_02_5d06");
        assert_eq!(place_of("Event/EventFlow/Dm_Gerudo_0020.bfevfl.zs"), "Dm_Gerudo_0020", "a flow's number is kept");
        // (the shape the pages read an area by: `<map>_Level_Area_<n>`, view.ts placeOf)
        assert_eq!(place_of("Logic/HyruleField_Level_Area_03.logic.module.ainb"), "HyruleField_Level_Area_03");
        assert_eq!(place_of("Logic/HyruleField_Level_Area_03_7087.ainb"), "HyruleField_Level_Area_03", "a copy's hash");
        assert_eq!(place_of("Logic/LakeHylia_Common_Level_Field_02_aa01.ainb"), "LakeHylia_Level_Field_02");
        assert_eq!(module_name("Gimmick_FocusOnGimmick_Basic_ff0d.logic.module"), "Gimmick_FocusOnGimmick_Basic");
    }

    #[test]
    fn a_set_is_a_trigger_of_game_data_and_a_get_is_not() {
        assert!(sets("TriggerGameDataSetBoolTrue"));
        assert!(sets("TriggerGameDataSetIntSum"));
        assert!(!sets("HoldGameDataGetBoolSimple"));
        assert!(!sets("TriggerGameDataGetSomething"));
    }

    #[test]
    fn the_home_is_where_it_is_set_else_a_cutscene_else_where_it_is_read() {
        let mut u = Uses::default();
        let (room, other, dm, npc) =
            (u.place("Room_12".into()), u.place("Room_13".into()), u.place("Dm_A".into()), u.place("Npc_B".into()));
        u.add(1, Use { place: other, set: false, by: String::new(), flow: false });
        u.add(1, Use { place: npc, set: false, by: String::new(), flow: true });
        u.add(1, Use { place: room, set: true, by: "ActorLogicTreasureBox".into(), flow: false });
        assert_eq!(u.home(1, ""), Some((room, "ActorLogicTreasureBox".into(), vec![other, npc])));
        u.add(2, Use { place: other, set: false, by: String::new(), flow: false });
        u.add(2, Use { place: npc, set: false, by: String::new(), flow: true });
        u.add(2, Use { place: dm, set: false, by: String::new(), flow: true });
        assert_eq!(u.home(2, "").map(|h| h.0), Some(dm), "a cutscene's before a talk's before a logic that reads it");
        u.add(3, Use { place: other, set: false, by: String::new(), flow: false });
        assert_eq!(u.home(3, "").map(|h| h.0), Some(other), "read only: where it is read");
        assert_eq!(u.home(4, ""), None, "used nowhere");
        // (its own area's: a set there before another area's, a room of it that reads it before a flow)
        let (fire, forest, forest_room) = (
            u.place("FireTemple_Level_Room_11".into()),
            u.place("ForestTemple_Gimmick".into()),
            u.place("ForestTemple_Level_Room_B".into()),
        );
        u.add(5, Use { place: fire, set: true, by: "Operate".into(), flow: false });
        u.add(5, Use { place: fire, set: true, by: "Operate".into(), flow: false });
        u.add(5, Use { place: forest, set: true, by: "Gimmick".into(), flow: false });
        assert_eq!(u.home(5, "ForestTemple").map(|h| (h.0, h.1)), Some((forest, "Gimmick".into())));
        assert_eq!(u.home(5, "").map(|h| h.0), Some(fire), "no area: where most sets are");
        u.add(6, Use { place: dm, set: false, by: String::new(), flow: true });
        u.add(6, Use { place: forest_room, set: false, by: String::new(), flow: false });
        assert_eq!(u.home(6, "ForestTemple").map(|h| h.0), Some(forest_room), "the room that reads it");
    }
}
