//! The Progress catalogue: what there is to do in the game, the save entry that tells whether each thing is done, what
//! it takes, and what the game writes when it is done. Evaluated here once for all its readers: the game's
//! `longshot/progress` service (the live game's values, `api::services::progress`) and the modtool ops the launcher
//! calls (a `progress.sav`), so the two always agree.
//!
//! Each line has a named id (`chest.forest_temple.boss_key_chest`), stable: mods and saved achievements refer to it.
//! The texts are not in the catalogue: they are strings by key ([`text`]), the line's id for its name.
//!
//! The catalogue names flags and enum values by the game's own names, read as their MurmurHash3 ([`hash`]); a token
//! made only of digits is a number. It names placements by reference (`@<map>:<actor>:<rank>`), never by their ids,
//! which are the game's data: each reader resolves them from the player's own game files ([`resolve`]). The save format: header, a table of (hash, value) pairs in 33 sections, the data,
//! then the list of 64-bit keys ended by 0. The game keeps no checksum.

#[cfg(test)]
mod tests;

use std::collections::{HashMap, HashSet};
use std::sync::LazyLock;

const MAGIC: u32 = 0x0102_0304;
const KEYS_ENTRY: u32 = 0xA3DB_7114; // the Bool64bitKey section entry that gives where the 64-bit keys start
const KEYS_SECTION: u32 = 32; // Bool64bitKey, last of the file's 33 sections

/// What went wrong, in words for the player.
#[derive(Debug, thiserror::Error)]
#[error("{0}")]
pub struct Error(String);

/// A result of this crate.
pub type Result<T> = std::result::Result<T, Error>;

fn fail<T>(text: impl Into<String>) -> Result<T> {
    Err(Error(text.into()))
}

/// A name's MurmurHash3 (x86, 32 bits, seed 0): how the game keys its flags and its enum values.
pub fn hash(name: &[u8]) -> u32 {
    const C1: u32 = 0xcc9e_2d51;
    const C2: u32 = 0x1b87_3593;
    let mix = |k: u32| k.wrapping_mul(C1).rotate_left(15).wrapping_mul(C2);
    let mut h = 0u32;
    let (blocks, tail) = name.as_chunks::<4>();
    for b in blocks {
        h ^= mix(u32::from_le_bytes(*b));
        h = h.rotate_left(13).wrapping_mul(5).wrapping_add(0xe654_6b64);
    }
    if !tail.is_empty() {
        h ^= mix(tail.iter().rev().fold(0, |k, &b| (k << 8) | u32::from(b)));
    }
    h ^= name.len() as u32;
    h ^= h >> 16;
    h = h.wrapping_mul(0x85eb_ca6b);
    h ^= h >> 13;
    h = h.wrapping_mul(0xc2b2_ae35);
    h ^ (h >> 16)
}

/// A token of the catalogue: a number, or a name read as its hash.
fn value(token: &str) -> Result<u32> {
    if token.is_empty() {
        return fail("a name or a number was expected");
    }
    if token.bytes().all(|b| b.is_ascii_digit()) {
        return token.parse().or_else(|_| fail(format!("{token} is too large")));
    }
    Ok(hash(token.as_bytes()))
}

/// How the save tells that a line is done.
#[derive(Debug, PartialEq)]
pub enum Test {
    /// Hash, default value: done when true.
    Bool(u32, u32),
    /// Hash, default, final value: done at the last step.
    Enum(u32, u32, u32),
    /// Hash, default, threshold (Gold Skulltula tokens, rupees).
    AtLeast(u32, u32, u32),
    /// Hash, default, values: a quest at one of these steps or later (a mask sold).
    OneOf(u32, u32, Vec<u32>),
    /// Its key, or the key + 2.
    GoldSkulltula(u64),
    /// A placement's 64-bit key.
    Key(u64),
    /// "not TEST": the game's own conditions can ask for something not done.
    Not(Box<Test>),
    /// "A/B": one thing kept in two fields (seen from two maps), either one is enough.
    Any(Vec<Test>),
    /// "count N A,B…": at least N of these (the Nth of things alike, done in any order: a Big Poe).
    Count(u32, Vec<Test>),
    /// A test the catalogue cannot write.
    Never,
}

impl Test {
    /// Every test in it, under a `not`, a `/` and a `count` too, is of a kind the catalogue writes (none is `Never`).
    fn known(&self) -> bool {
        match self {
            Test::Never => false,
            Test::Not(t) => t.known(),
            Test::Any(v) | Test::Count(_, v) => v.iter().all(Test::known),
            _ => true,
        }
    }
}

/// One thing to do.
pub struct Item {
    /// Its id: `<kind>.<area>.<name>`, lower case, named, stable (API: mods and saved achievements refer to it). Its
    /// texts are the strings `<id>` (its name), `<id>.reward`, `<id>.needs` and `<id>.detail` ([`text`]).
    pub id: String,
    /// The chapter of the story it belongs to (an index below [`Catalogue::chapters`]).
    pub chapter: usize,
    /// Where the catalogue lists it: an area key, "Story" or "SideQuests".
    pub place: String,
    /// The game area it happens in (its map's key, as `GameState.map` begins).
    pub area: String,
    /// A key of [`KINDS`].
    pub kind: String,
    /// How the save tells that it is done.
    pub test: Test,
    /// The same test as the catalogue writes it (`bool IsGet.Weapon_Bow 0`, `gs 1234`; README, `test`).
    pub test_text: String,
    /// What it takes: paths (one is enough), each a list of requirements (all needed), each a choice of tests.
    needs: Vec<Vec<Vec<Test>>>,
    /// The same needs as the catalogue writes them, each test its text (`bool IsGet.Weapon_Bow 0`).
    pub needs_text: Vec<Vec<Vec<String>>>,
    /// The placement ids its test reads, where a map has them: a placement's key, a Gold Skulltula's two (its key and
    /// the key + 2), a chest's (`IsTreasureBoxOpen.<id>`).
    pub placements: Vec<u64>,
    /// What the game writes when it is done, as the catalogue writes it: `;`-separated operations (see [`complete`]).
    pub effects: String,
    /// What it gives: an index of [`REWARDS`].
    pub reward: usize,
}

/// The whole catalogue.
pub struct Catalogue {
    /// How many chapters the story has: their names are the strings `chapter.<n>`.
    pub chapters: usize,
    /// The areas' keys, in the catalogue's order: their names are the strings `place.<key>` (the game's own name,
    /// `content.read.mapName`, is the one to show where it has one).
    pub places: Vec<String>,
    /// The totals the game counts to (`#stat` lines).
    pub stats: HashMap<String, u32>,
    /// The same totals' flags (hearts, magic, Pieces of Heart, tokens, rupees), in the catalogue's order.
    pub stat_names: Vec<String>,
    /// The things to do, in the catalogue's order.
    pub items: Vec<Item>,
    /// Every flag its tests and needs read, by hash, each once: what a reader of the live game reads.
    pub hashes: Vec<u32>,
    /// Every 64-bit key (placement) they read, each once.
    pub keys: Vec<u64>,
}

/// A line's state in a save.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum State {
    /// Done.
    Done,
    /// Not done, and one of its paths has every need met: it can be got now.
    Available,
    /// Not done, and none of its paths has every need met yet.
    Locked,
}

impl State {
    /// Its name in the API: `done`, `available` or `locked`.
    #[must_use]
    pub fn key(self) -> &'static str {
        match self {
            State::Done => "done",
            State::Available => "available",
            State::Locked => "locked",
        }
    }
}

impl Item {
    /// Its name in `language` ([`text`]).
    pub fn name(&self, language: &str) -> &'static str {
        text(language, &self.id).unwrap_or("")
    }
    /// What it gives, what it needs, the detail (`<id>.reward`, `.needs`, `.detail`), in `language`; each may be empty.
    pub fn parts(&self, language: &str) -> [&'static str; 3] {
        ["reward", "needs", "detail"].map(|p| text(language, &format!("{}.{p}", self.id)).unwrap_or(""))
    }
    /// Done in this save.
    pub fn done(&self, s: &Save) -> bool {
        check(&self.test, s)
    }
    /// Feasible now: one of the paths whose every requirement the save meets (nothing to check: feasible).
    pub fn feasible(&self, s: &Save) -> bool {
        self.needs.is_empty() || self.needs.iter().any(|path| path.iter().all(|need| need.iter().any(|t| check(t, s))))
    }
    /// Its state in this save.
    pub fn state(&self, s: &Save) -> State {
        if self.done(s) {
            State::Done
        } else if self.feasible(s) {
            State::Available
        } else {
            State::Locked
        }
    }
    /// Whether marking it done is known (the catalogue says what the game writes for it).
    pub fn can_mark(&self) -> bool {
        !self.effects.is_empty()
    }
}

/// The kinds of lines, in the order an area shows them: (catalogue key, label in English; names: the strings
/// `kind.<key>`).
pub const KINDS: &[(&str, &str)] = &[
    ("story", "Story"),
    ("quest", "Side quests"),
    ("minigame", "Minigames"),
    ("trade", "Trades"),
    ("chest", "Chests"),
    ("heart", "Pieces of Heart and containers"),
    ("fairy", "Great Fairies"),
    ("bean", "Magic beans"),
    ("poe", "Big Poes"),
    ("skulltula", "Gold Skulltulas"),
];

/// The kinds whose lines say what they give by their kind or their name (a Piece of Heart, a token): a list need not
/// repeat their reward.
pub const REWARD_IN_NAME: &[&str] = &["heart", "skulltula", "fairy", "bean", "poe"];

/// The kinds of reward the list can be filtered by: (catalogue key, label in English; names: the strings
/// `reward.<key>`). The last one takes what no other fits.
pub const REWARDS: &[(&str, &str)] = &[
    ("item", "One-off items"),
    ("heart", "Pieces of Heart and containers"),
    ("skulltula", "Gold Skulltulas"),
    ("fairy", "Great Fairy gifts"),
    ("rupees", "Rupees"),
    ("dungeon", "Keys and dungeon items"),
    ("upgrade", "Ammo and upgrades"),
    ("other", "Everything else"),
];

/// The words a line's needs text uses, by the key of their string (`needs.<key>`): each string lists them in its
/// language, lower case, `|` between them. `adult_only` and `child_only`: the items only one age uses (a need naming
/// one says its age already); `adult_has`: what an adult has had since the story's way to the Master Sword; `adult`
/// and `child`: the words a text ends with after ` · ` for an age; `or`: the word between two ways.
pub const NEEDS_WORDS: &[&str] = &["adult_only", "child_only", "adult_has", "adult", "child", "or"];

/// The game's areas in the order the story reaches them (the game's own area keys; names: the strings `place.<key>`;
/// an area not listed comes after them), then the Boss Rush, which replays the bosses and is left for last.
pub const AREA_ORDER: &[&str] = &[
    "KokiriForest",
    "InsideTheDekuTree",
    "LostWood",
    "SacredForestMeadow",
    "HyruleField",
    "LonLonRanch",
    "Market",
    "HyruleCastle",
    "KakarikoVillage",
    "Graveyard",
    "DeathMountainTrail",
    "GoronCity",
    "DodongoCavern",
    "DeathMountainCrater",
    "ZoraRiver",
    "ZoraDomain",
    "ZoraFountain",
    "InsideJabuJabuBelly",
    "LakeHylia",
    "TimeTemple",
    "ForestTemple",
    "FireTemple",
    "IceCavern",
    "WaterTemple",
    "BottomOfTheWell",
    "ShadowTemple",
    "GerudoValley",
    "GerudoFortress",
    "GerudoTrainingGround",
    "HountedWasteland",
    "DesertColossus",
    "SpiritTemple",
    "GanonCastle",
    "InsideGanonCastle",
    "BossRush",
];

impl Catalogue {
    /// Reads a catalogue (README): "# " comments, "#chapter", "#place" and "#stat" lines, then one line per thing to
    /// do: id, chapter, place, area, kind, reward, test, needs, effects.
    pub fn read(text: &str) -> Result<Catalogue> {
        let mut c = Catalogue {
            chapters: 0,
            places: vec![],
            stats: HashMap::new(),
            stat_names: vec![],
            items: vec![],
            hashes: vec![],
            keys: vec![],
        };
        let mut ids = HashSet::new();
        for (n, line) in text.lines().enumerate() {
            let col: Vec<&str> = line.split('\t').collect();
            let field = |i: usize| col.get(i).copied().unwrap_or("").to_string();
            let at = |e: Error| Error(format!("catalogue line {}: {e}", n + 1));
            match col[0] {
                "" => {}
                c0 if c0.starts_with("# ") => {}
                "#chapter" => {
                    if number::<usize>(col.get(1)).map_err(at)? != c.chapters {
                        return Err(at(Error("the chapters are numbered from 0, in order".into())));
                    }
                    c.chapters += 1;
                }
                "#place" => c.places.push(field(1)),
                "#stat" => {
                    c.stats.insert(field(1), number(col.get(2)).map_err(at)?);
                    c.stat_names.push(field(1));
                }
                id => {
                    if col.len() != 9 {
                        return Err(at(Error("9 columns expected".into())));
                    }
                    if col[6..].iter().any(|c| c.contains('@')) {
                        return Err(at(Error("a placement reference: resolve the text first".into())));
                    }
                    if !valid_id(id) || !ids.insert(id.to_owned()) {
                        return Err(at(Error(format!("{id:?}: an id is kind.area.name, lower case, once"))));
                    }
                    let kind = field(4);
                    if !id.starts_with(&format!("{kind}.")) || !KINDS.iter().any(|k| k.0 == kind) {
                        return Err(at(Error(format!("{kind:?} is no kind, or not the id's"))));
                    }
                    let Some(reward) = REWARDS.iter().position(|r| r.0 == col[5]) else {
                        return Err(at(Error(format!("{:?} is no reward", col[5]))));
                    };
                    // the needs: "path|path", path = "requirement;requirement", requirement = "test/test"
                    let (mut needs, mut needs_text) = (vec![], vec![]);
                    for path in col[7].split('|').filter(|s| !s.is_empty()) {
                        let (mut all, mut all_text) = (vec![], vec![]);
                        for need in path.split(';') {
                            all.push(need.split('/').map(read_test).collect::<Result<Vec<_>>>().map_err(at)?);
                            all_text.push(need.split('/').map(str::to_owned).collect());
                        }
                        needs.push(all);
                        needs_text.push(all_text);
                    }
                    // the effects that read a test or a list: read here, so a wrong one fails the catalogue, not a mark
                    for op in col[8].split(';').map(str::trim) {
                        match op.split_once(' ').unwrap_or((op, "")) {
                            ("need", t) => {
                                if !read_test(t).map_err(at)?.known() {
                                    return Err(at(Error(format!("{op:?}: a test of no kind it knows"))));
                                }
                            }
                            ("tally", t) => {
                                read_tally(t).map_err(at)?;
                            }
                            _ => {}
                        }
                    }
                    let chapter: usize = number(col.get(1)).map_err(at)?;
                    if chapter >= c.chapters {
                        return Err(at(Error(format!("chapter {chapter} is not one of the #chapter lines"))));
                    }
                    c.items.push(Item {
                        id: id.to_owned(),
                        chapter,
                        place: field(2),
                        area: field(3),
                        kind,
                        test: read_test(col[6]).map_err(at)?,
                        test_text: field(6),
                        needs,
                        needs_text,
                        placements: placements_of(col[6]),
                        effects: field(8),
                        reward,
                    });
                }
            }
        }
        if c.items.is_empty() || c.chapters == 0 {
            return fail("empty catalogue");
        }
        let (mut hashes, mut keys) = (HashSet::new(), HashSet::new());
        for i in &c.items {
            for t in std::iter::once(&i.test).chain(i.needs.iter().flatten().flatten()) {
                reads(t, &mut hashes, &mut keys);
            }
        }
        c.hashes = hashes.into_iter().collect();
        c.hashes.sort_unstable();
        c.keys = keys.into_iter().collect();
        c.keys.sort_unstable();
        Ok(c)
    }

    /// The line of that id, and its index.
    pub fn line(&self, id: &str) -> Option<(usize, &Item)> {
        self.items.iter().enumerate().find(|(_, i)| i.id == id)
    }
}

/// `kind.area.name`: three parts of lower-case letters, digits and `_`, the first letters only.
fn valid_id(id: &str) -> bool {
    let parts: Vec<&str> = id.split('.').collect();
    parts.len() == 3
        && parts
            .iter()
            .all(|p| !p.is_empty() && p.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_'))
        && parts[0].bytes().all(|b| b.is_ascii_lowercase())
}

/// The flags (by hash) and the 64-bit keys a test reads.
fn reads(t: &Test, hashes: &mut HashSet<u32>, keys: &mut HashSet<u64>) {
    match t {
        Test::Bool(h, _) | Test::Enum(h, _, _) | Test::AtLeast(h, _, _) | Test::OneOf(h, _, _) => {
            hashes.insert(*h);
        }
        Test::GoldSkulltula(k) => {
            keys.insert(*k);
            keys.insert(k + 2);
        }
        Test::Key(k) => {
            keys.insert(*k);
        }
        Test::Not(t) => reads(t, hashes, keys),
        Test::Any(v) | Test::Count(_, v) => v.iter().for_each(|t| reads(t, hashes, keys)),
        Test::Never => {}
    }
}

/// The placement ids a line's test (its text) reads, where a map has them: `key K`, `at K`, `gs K` (K and K + 2), a chest's
/// `IsTreasureBoxOpen.<id>`, a bean soil's `IsPlantedMagicBean_SmallFarm.<id>`, and those of the tests a `count` counts;
/// a test under `not` is no place of the line's.
fn placements_of(test: &str) -> Vec<u64> {
    let mut out = vec![];
    for t in test.split('/').filter(|t| !t.starts_with("not ")) {
        if let Some(counted) = t.strip_prefix("count ") {
            out.extend(counted.split_once(' ').map_or("", |c| c.1).split(',').map(str::trim).flat_map(placements_of));
            continue;
        }
        let w: Vec<&str> = t.split(' ').collect();
        // (0: a reference the player's game did not have, [`resolve`])
        let id = |s: Option<&&str>| s.and_then(|s| s.parse::<u64>().ok()).filter(|&k| k != 0);
        match w[0] {
            "key" | "at" => out.extend(id(w.get(1))),
            "gs" => out.extend(id(w.get(1)).into_iter().flat_map(|k| [k, k + 2])),
            "bool" => out.extend(id(w
                .get(1)
                .and_then(|f| {
                    f.strip_prefix("IsTreasureBoxOpen.").or_else(|| f.strip_prefix("IsPlantedMagicBean_SmallFarm."))
                })
                .as_ref())),
            _ => {}
        }
    }
    out
}

/// The catalogue Longshot ships (`data/catalogue.tsv`), its placements named by reference: [`resolve`] it against the
/// player's game, then [`Catalogue::read`] it.
pub const SOURCE: &str = include_str!("../data/catalogue.tsv");

/// The shipped catalogue with no placement resolved (each reference read as 0, its line never done and not markable):
/// for what does not depend on the player's game, its lines' ids and fields, chapters, places and totals.
pub static OUTLINE: LazyLock<std::result::Result<Catalogue, String>> =
    LazyLock::new(|| Catalogue::read(&resolve(SOURCE, &HashMap::new()).text).map_err(|e| e.to_string()));

/// A map's placements of an actor (`(map, actor)`, as `content.read.placements` takes them): their ids.
pub type Placements = HashMap<(String, String), Vec<u64>>;

/// A placement named in the catalogue: `@<map>:<actor>`, the only placement of that actor in that map (its two layers,
/// `_Dynamic` and `_Static`, together); `@<map>:<actor>:<rank>`, the rank-th of them by id, from 1, the smallest first;
/// either followed by `+N` or `-N`, a number added to the id (a Gold Skulltula's other key). The map and the actor are
/// the game's names, as `content.read.placements` takes them.
struct Reference<'t> {
    map: &'t str,
    actor: &'t str,
    rank: Option<usize>,
    offset: i64,
}

/// The reference at the start of `s` (after its `@`), and its length.
fn reference(s: &str) -> Option<(Reference<'_>, usize)> {
    let name = |s: &str| s.find(|c: char| !(c.is_ascii_alphanumeric() || c == '_')).unwrap_or(s.len());
    let map_end = name(s);
    let rest = s[map_end..].strip_prefix(':')?;
    let actor_end = name(rest);
    let (map, actor) = (&s[..map_end], &rest[..actor_end]);
    if map.is_empty() || actor.is_empty() {
        return None;
    }
    let mut at = map_end + 1 + actor_end;
    let digits = |s: &str| s.find(|c: char| !c.is_ascii_digit()).unwrap_or(s.len());
    let mut rank = None;
    if let Some(r) = s[at..].strip_prefix(':') {
        let n = digits(r);
        rank = Some(r[..n].parse().ok().filter(|&r: &usize| r > 0)?);
        at += 1 + n;
    }
    let mut offset = 0;
    if let Some(sign @ ('+' | '-')) = s[at..].chars().next() {
        let n = digits(&s[at + 1..]);
        let v: i64 = s[at + 1..at + 1 + n].parse().ok()?;
        offset = if sign == '-' { -v } else { v };
        at += 1 + n;
    }
    Some((Reference { map, actor, rank, offset }, at))
}

/// Every (map, actor) the references of `text` name, each once, sorted: the placements [`resolve`] needs.
pub fn references(text: &str) -> Vec<(String, String)> {
    let mut out: Vec<(String, String)> = text
        .lines()
        .filter(|l| !l.starts_with('#'))
        .flat_map(|l| l.split('@').skip(1))
        .filter_map(|s| reference(s).map(|(r, _)| (r.map.to_owned(), r.actor.to_owned())))
        .collect();
    out.sort_unstable();
    out.dedup();
    out
}

/// A catalogue's text with its references resolved.
pub struct Resolved {
    /// The text, each reference written as its placement's id (decimal), for [`Catalogue::read`].
    pub text: String,
    /// The references the placements given did not have (written as 0; their line's test made `never` and its
    /// effects left out, so it is never done nor marked): a map or an actor the game lacks, or a rank past its
    /// placements.
    pub unresolved: Vec<String>,
}

/// `text` with each placement reference (README) written as its id, from `placements` (the player's own game's, read
/// at run time: the catalogue holds no id). A line with a reference not found is unresolved whole: its test `never`
/// (never done, whatever else it names) and no effects (not markable); the reference is written as 0. The exception is
/// an `at` reference in the test: a map point alone, it is written as 0 (no point) and the line is left as it is.
pub fn resolve(text: &str, placements: &Placements) -> Resolved {
    let mut sorted: HashMap<(&str, &str), Vec<u64>> = HashMap::new();
    for ((m, a), ids) in placements {
        let mut ids = ids.clone();
        ids.sort_unstable();
        ids.dedup();
        sorted.insert((m.as_str(), a.as_str()), ids);
    }
    let mut unresolved = vec![];
    let mut lines = vec![];
    for line in text.split('\n') {
        if line.starts_with('#') || !line.contains('@') {
            lines.push(line.to_owned());
            continue;
        }
        let mut missing = false;
        let mut col: Vec<String> = line.split('\t').map(str::to_owned).collect();
        for (ci, c) in col.iter_mut().enumerate().skip(6) {
            let mut out = String::with_capacity(c.len());
            let mut rest = c.as_str();
            while let Some(at) = rest.find('@') {
                out.push_str(&rest[..at]);
                let after = &rest[at + 1..];
                let Some((r, len)) = reference(after) else {
                    out.push('@');
                    rest = after;
                    continue;
                };
                let id = sorted.get(&(r.map, r.actor)).and_then(|ids| match r.rank {
                    None if ids.len() == 1 => Some(ids[0]),
                    None => None,
                    Some(n) => ids.get(n - 1).copied(),
                });
                match id.and_then(|id| id.checked_add_signed(r.offset)) {
                    Some(id) => out.push_str(&id.to_string()),
                    None => {
                        // (an `at` reference is a map point alone: left out, the line keeps its tests and effects)
                        let map_only = ci == 6 && out.rsplit('/').next().is_some_and(|alt| alt.starts_with("at "));
                        missing |= !map_only;
                        unresolved.push(format!("@{}", &after[..len]));
                        out.push('0');
                    }
                }
                rest = &after[len..];
            }
            out.push_str(rest);
            *c = out;
        }
        // (a line with a reference missing is unresolved whole: never done, not even through an alternative that
        // resolved, nor through a `not`, and never marked)
        if missing {
            if let Some(test) = col.get_mut(6) {
                "never".clone_into(test);
            }
            if let Some(effects) = col.get_mut(8) {
                effects.clear();
            }
        }
        lines.push(col.join("\t"));
    }
    unresolved.sort_unstable();
    unresolved.dedup();
    Resolved { text: lines.join("\n"), unresolved }
}

/// Made-up placements for every reference of `text`: as many ids as its ranks ask, none of them the game's. For tests,
/// which never hold the game's ids.
pub fn test_placements(text: &str) -> Placements {
    let mut need: HashMap<(String, String), usize> = HashMap::new();
    for s in text.lines().filter(|l| !l.starts_with('#')).flat_map(|l| l.split('@').skip(1)) {
        if let Some((r, _)) = reference(s) {
            let n = need.entry((r.map.to_owned(), r.actor.to_owned())).or_default();
            *n = (*n).max(r.rank.unwrap_or(1));
        }
    }
    need.into_iter()
        .map(|(k, n)| {
            let base = u64::from(hash(format!("{}:{}", k.0, k.1).as_bytes())) << 16;
            (k, (1..=n as u64).map(|i| base + i * 4).collect())
        })
        .collect()
}

/// The languages the catalogue's texts are written in (`strings/<language>.json`), English first: the one every key
/// has, which the others fall back to.
pub const LANGUAGES: [&str; 4] = ["en", "fr", "es", "zh-Hans"];

/// The texts of each of [`LANGUAGES`], by key, read at their first use.
static STRINGS: [LazyLock<HashMap<String, String>>; 4] = [
    LazyLock::new(|| serde_json::from_str(include_str!("../strings/en.json")).unwrap_or_default()),
    LazyLock::new(|| serde_json::from_str(include_str!("../strings/fr.json")).unwrap_or_default()),
    LazyLock::new(|| serde_json::from_str(include_str!("../strings/es.json")).unwrap_or_default()),
    LazyLock::new(|| serde_json::from_str(include_str!("../strings/zh-Hans.json")).unwrap_or_default()),
];

/// A text of the catalogue by its key (a line's id for its name, `<id>.reward`, `<id>.needs`, `<id>.detail`,
/// `chapter.<n>`, `place.<key>`, `kind.<key>`, `reward.<key>`, `needs.<word>`), in `language` (`fr`, `es`, `pt-BR`:
/// the language, else its part before `-`), in English when that language does not have it; `None` for a key no
/// language has.
pub fn text(language: &str, key: &str) -> Option<&'static str> {
    let base = language.split('-').next().unwrap_or(language);
    let at = LANGUAGES.iter().position(|l| *l == language).or_else(|| LANGUAGES.iter().position(|l| *l == base));
    at.and_then(|i| STRINGS[i].get(key)).or_else(|| STRINGS[0].get(key)).map(String::as_str)
}

fn number<T: std::str::FromStr>(t: Option<&&str>) -> Result<T> {
    t.and_then(|s| s.parse().ok()).ok_or_else(|| Error(format!("a number was expected: {t:?}")))
}

/// "bool F D", "enum F D END", "min F D N", "oneof F D V…", "gs ID", "key ID", "not TEST", "TEST/TEST" (either),
/// "count N TEST,TEST…" (at least N of them, N from 1 to their number; its tests of the kinds above, without `/` and
/// no `count`, else refused); anything else is never done ("at ID": a place on the map alone, for a thing the save
/// does not tell apart). F, D, END and V are names or numbers.
fn read_test(text: &str) -> Result<Test> {
    if let Some(rest) = text.strip_prefix("not ") {
        return Ok(Test::Not(Box::new(read_test(rest)?)));
    }
    if text.contains('/') {
        return Ok(Test::Any(text.split('/').map(read_test).collect::<Result<_>>()?));
    }
    let t: Vec<&str> = text.split(' ').collect();
    let v = |i: usize| value(t.get(i).copied().unwrap_or(""));
    Ok(match t[0] {
        "bool" => Test::Bool(v(1)?, v(2)?),
        "enum" => Test::Enum(v(1)?, v(2)?, v(3)?),
        "min" => Test::AtLeast(v(1)?, v(2)?, v(3)?),
        "gs" => Test::GoldSkulltula(number(t.get(1))?),
        "key" => Test::Key(number(t.get(1))?),
        "oneof" => Test::OneOf(v(1)?, v(2)?, t.iter().skip(3).map(|x| value(x)).collect::<Result<_>>()?),
        "count" => {
            let n: u32 = number(t.get(1))?;
            let counted: Vec<&str> = text.splitn(3, ' ').nth(2).unwrap_or("").split(',').map(str::trim).collect();
            if n == 0 || n as usize > counted.len() {
                return fail(format!("{text:?}: a count is of 1 to as many as its tests ({})", counted.len()));
            }
            Test::Count(n, counted.into_iter().map(read_counted).collect::<Result<_>>()?)
        }
        // (a "," only lists a count's tests: here, a "/" cut a count's list short)
        _ if text.contains(',') => return fail(format!("{text:?}: a \",\" outside a count (its tests take no \"/\")")),
        _ => Test::Never,
    })
}

/// One of a `count`'s tests: a test of a known kind (`not` before it or not), without `/` and not a `count`; any other
/// is refused, where a line's own test would be never done.
fn read_counted(item: &str) -> Result<Test> {
    let mut kind = item;
    while let Some(rest) = kind.strip_prefix("not ") {
        kind = rest;
    }
    match kind.split(' ').next().unwrap_or("") {
        _ if item.is_empty() => fail("a count's test is empty"),
        _ if item.contains('/') => fail(format!("{item:?}: a count's tests take no \"/\"")),
        "count" => fail(format!("{item:?}: a count within a count")),
        "bool" | "enum" | "min" | "oneof" | "gs" | "key" => read_test(item),
        other => fail(format!("{item:?}: {other:?} is no test a count can count")),
    }
}

/// A `tally N F1,F2…` effect's N and flags: N from 1 to as many as the flags, each a name or a number.
fn read_tally(args: &str) -> Result<(usize, Vec<u32>)> {
    let a: Vec<&str> = args.split(' ').collect();
    let flags: Vec<u32> = a.get(1).copied().unwrap_or("").split(',').map(value).collect::<Result<_>>()?;
    let n: usize = number(a.first())?;
    if a.len() != 2 || n == 0 || n > flags.len() {
        return fail(format!("\"tally {args}\": tally N F1,F2… (N from 1 to as many as the flags)"));
    }
    Ok((n, flags))
}

/// What a progress.sav holds: the table's values by hash, and the 64-bit keys that are set.
pub struct Save {
    /// The table's values by hash (an enum's value is the hash of its name).
    pub values: HashMap<u32, u32>,
    /// The placements' 64-bit keys that are set.
    pub keys: HashSet<u64>,
}

fn word(d: &[u8], o: usize) -> Option<u32> {
    Some(u32::from_le_bytes(d.get(o..o + 4)?.try_into().ok()?))
}

/// The table's pairs: (offset of the pair, section, hash, value), section starts left out.
fn pairs(d: &[u8]) -> impl Iterator<Item = (usize, u32, u32, u32)> + '_ {
    let end = (word(d, 8).unwrap_or(0) as usize).min(d.len());
    let mut section = u32::MAX;
    (0x20..end.saturating_sub(7)).step_by(8).filter_map(move |o| {
        let (h, v) = (word(d, o)?, word(d, o + 4)?);
        if h == 0 {
            section = v;
            return None;
        }
        Some((o, section, h, v))
    })
}

/// Where the 64-bit key list starts: after the table (a damaged file pointing inside it is not read), within the file.
fn keys_start(d: &[u8]) -> Option<usize> {
    keys_entry(d).map(|(_, start)| start)
}

/// The key list's entry in the table: where its pair is, and where the list starts ([`keys_start`]).
fn keys_entry(d: &[u8]) -> Option<(usize, usize)> {
    let table_end = word(d, 8)? as usize;
    pairs(d)
        .find(|&(_, s, h, _)| s == KEYS_SECTION && h == KEYS_ENTRY)
        .map(|(o, _, _, v)| (o, v as usize))
        .filter(|&(_, p)| p >= table_end && p > 0 && p <= d.len())
}

/// Where a value's pair and the key list's entry are in a save ([`Save::locate`]): the places [`Save::value_at`] reads
/// again in a save of the same layout (the game's saves of one build list the same flags in the same order, and the
/// key list after a block of data whose size varies).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Place {
    /// The value's pair.
    pub at: usize,
    /// The key list's entry, the pair whose value is where the key list starts.
    pub keys: usize,
}

/// The keys from `start`, and where the list ends (after its 0); None for a list cut short (a file being written).
fn key_list(d: &[u8], start: usize) -> Option<(Vec<u64>, usize)> {
    let (mut keys, mut p) = (vec![], start);
    loop {
        let k = u64::from_le_bytes(d.get(p..p + 8)?.try_into().ok()?);
        p += 8;
        if k == 0 {
            return Some((keys, p));
        }
        keys.push(k);
    }
}

impl Save {
    /// None for a file in another format, or still being written.
    pub fn read(d: &[u8]) -> Option<Save> {
        if word(d, 0)? != MAGIC || word(d, 8)? as usize > d.len() {
            return None;
        }
        // (the first pair of a hash, as the game reads it and as `complete` writes it)
        let mut values = HashMap::new();
        for p in pairs(d).filter(|p| p.1 != KEYS_SECTION) {
            values.entry(p.2).or_insert(p.3);
        }
        let (keys, _) = key_list(d, keys_start(d)?)?;
        Some(Save { values, keys: keys.into_iter().collect() })
    }

    /// One value of a progress.sav's table, as [`Save::read`] would give it in `values` (the first pair of the hash),
    /// read in place (no table or key set made), and its [`Place`]: where [`Save::value_at`] reads it again in a save
    /// of the same layout. None for a file [`Save::read`] refuses, or a hash it does not hold.
    pub fn locate(d: &[u8], hash: u32) -> Option<(Place, u32)> {
        if word(d, 0)? != MAGIC || word(d, 8)? as usize > d.len() {
            return None;
        }
        // (a key list cut short is a file being written, refused as `read` refuses it)
        let (keys, mut p) = keys_entry(d)?;
        while u64::from_le_bytes(d.get(p..p + 8)?.try_into().ok()?) != 0 {
            p += 8;
        }
        pairs(d).find(|p| p.1 != KEYS_SECTION && p.2 == hash).map(|p| (Place { at: p.0, keys }, p.3))
    }

    /// The bytes a value read at its [`Place`] takes: the file's first [`Save::HEAD`] (its magic and where its table
    /// ends), the [`Save::PAIR`] at each place, and its last [`Save::TAIL`] (the key list's end): 36 bytes in all.
    pub const HEAD: usize = 12;
    /// A pair of the table: a hash and its value.
    pub const PAIR: usize = 8;
    /// The key list's last entry, its end: a 0.
    pub const TAIL: usize = 8;

    /// The value of `hash` read at the [`Place`] [`Save::locate`] found in another save, from a file of `len` bytes
    /// whose first bytes are `head`, whose pairs at the two places are `pair` and `keys`, and whose last bytes are
    /// `tail`. Some when the file is of the game's format, both places are pairs inside its table, `pair` is `hash`'s
    /// and `keys` the key list's entry, and the file's last 8 bytes, a whole number of entries from where that key
    /// list starts (past the table), are 0: the list ends within the file, as [`Save::read`] needs. It is stricter
    /// than `read` about anything after the list's end (other bytes there are refused); None otherwise (read the file
    /// whole then). The pairs before the place are not looked at: the game's saves hold each hash once.
    pub fn value_at(
        head: &[u8],
        pair: &[u8],
        keys: &[u8],
        tail: &[u8],
        place: Place,
        len: u64,
        hash: u32,
    ) -> Option<u32> {
        let table_end = u64::from(word(head, 8)?);
        let in_table = |at: usize| {
            u64::try_from(at).is_ok_and(|a| {
                a >= 0x20 && (a - 0x20).is_multiple_of(8) && a.checked_add(8).is_some_and(|e| e <= table_end)
            })
        };
        let start = u64::from(word(keys, 4)?);
        let ends_with_keys = start >= table_end
            && start + 8 <= len
            && (len - start).is_multiple_of(8)
            && tail.len() == Self::TAIL
            && tail.iter().all(|&b| b == 0);
        let places = in_table(place.at) && in_table(place.keys) && word(keys, 0)? == KEYS_ENTRY;
        if word(head, 0)? != MAGIC || !places || !ends_with_keys || word(pair, 0)? != hash {
            return None;
        }
        word(pair, 4)
    }
}

/// Where a slot's `caption.sav` (the file list's record of the save) holds its scene's name and its map's, 64 bytes
/// each, ended by a 0 when shorter: `<area>/<map>` (`Graveyard/Graveyard_Child`), then the map's.
const CAPTION_NAMES: [usize; 2] = [684, 748];

/// The area a save was made in, from the start of its slot's `caption.sav` (its first [`CAPTION_READ`] bytes): its
/// scene's area key (`Graveyard`, a key of the places). None for a file of another layout or cut short, as the host's
/// `caption_json` (host/control.c) reads it: [`CAPTION_READ`] bytes at least, starting `04 03 02 01`, the scene's and
/// the map's names both printable ASCII; None too for a caption without a scene.
pub fn caption_area(d: &[u8]) -> Option<String> {
    if d.len() < CAPTION_READ || !d.starts_with(&[4, 3, 2, 1]) {
        return None;
    }
    let name = |at: usize| {
        let raw = &d[at..at + 64];
        let s = &raw[..raw.iter().position(|&b| b == 0).unwrap_or(raw.len())];
        s.iter().all(|b| (0x20..=0x7e).contains(b)).then_some(s)
    };
    let (scene, _map) = (name(CAPTION_NAMES[0])?, name(CAPTION_NAMES[1])?);
    let area = std::str::from_utf8(scene).ok()?.split('/').next()?;
    (!area.is_empty()).then(|| area.to_owned())
}

/// How much of a `caption.sav` [`caption_area`] reads: its header, as the host's `caption_json` reads it (the names,
/// the thumbnail's size at 1392 and the thumbnail's first bytes).
pub const CAPTION_READ: usize = 1400;

/// A save that holds only `values` (one section) and the 64-bit `keys`, in the game's format: no game data, for the
/// tests of what reads and writes saves.
pub fn blank_save(values: &[(u32, u32)], keys: &[u64]) -> Vec<u8> {
    blank_save_with_data(values, keys, 0)
}

/// [`blank_save`] with `data` bytes between its table and its key list, as the game's saves have (a block whose size
/// varies from save to save, not always a whole number of 8-byte entries).
#[must_use]
pub fn blank_save_with_data(values: &[(u32, u32)], keys: &[u64], data: usize) -> Vec<u8> {
    let mut table = vec![(0, 0)];
    table.extend(values);
    table.extend([(0, KEYS_SECTION), (KEYS_ENTRY, 0)]);
    let end = 0x20 + table.len() * 8;
    let mut d = vec![0u8; 0x20];
    d[..4].copy_from_slice(&MAGIC.to_le_bytes());
    d[8..12].copy_from_slice(&(end as u32).to_le_bytes());
    for (h, v) in table {
        d.extend(h.to_le_bytes());
        d.extend(if h == KEYS_ENTRY { (end + data) as u32 } else { v }.to_le_bytes());
    }
    // (data that is no 0 in a row of 8, so a reader that takes it for keys finds no end in it)
    d.extend((0..data).map(|i| 0xA0 | (i % 16) as u8));
    let mut keys = keys.to_vec();
    keys.sort_unstable();
    for k in keys.iter().chain([&0]) {
        d.extend(k.to_le_bytes());
    }
    d
}

/// Whether the save meets a test (a value missing from the save reads as the test's default).
pub fn check(t: &Test, s: &Save) -> bool {
    let value = |h: &u32, d: &u32| *s.values.get(h).unwrap_or(d);
    match t {
        Test::Bool(h, d) => value(h, d) != 0,
        Test::Enum(h, d, f) => value(h, d) == *f,
        Test::AtLeast(h, d, n) => value(h, d) >= *n,
        Test::OneOf(h, d, v) => v.contains(&value(h, d)),
        Test::GoldSkulltula(k) => s.keys.contains(k) || s.keys.contains(&(k + 2)),
        Test::Key(k) => s.keys.contains(k),
        Test::Not(t) => !check(t, s),
        Test::Any(v) => v.iter().any(|t| check(t, s)),
        Test::Count(n, v) => v.iter().filter(|t| check(t, s)).count() >= *n as usize,
        Test::Never => false,
    }
}

/// The save `d` with line `item` done, as the game itself would have it: its effects (catalogue column 11, worked out
/// from the game's event flows and item table) applied in order. Refused for a line done already (there is no going
/// back) or not feasible yet (the save would hold a state the game cannot reach). The result must read back with the
/// line done, else nothing comes out.
///
/// Effects, ";" between them: `set F V`; `step F V O1,O2…` (a quest step, never backwards in the order O);
/// `from F V O…` (the following ones only if step F was before V at the start); `key K`; `stock S N CAP` (a counter
/// raised by N within CAP, or lowered for a negative N; CAP = `max:M` or `bag:F1=T1,F2=T2…[|base:B]`, the largest bag
/// held); `fill S CAP`; `piece P L M` (a Piece of Heart: four make a heart); `container L M`; `heal L M`;
/// `bottle OK1:ITEM1,… EMPTY FULL` (the first empty bottle filled); `newbottle OK1:ITEM1,… HELD CONTENT` (a bottle
/// given: the first slot not held takes it with CONTENT, HELD grows by one); `upgrade F1&G1,F2&G2,…` (the level after
/// the largest held, by its first flag, gets each of its flags set); `need TEST` (refused unless the save meets TEST
/// as it was before the mark: an order the catalogue keeps on its marks, where the game keeps none, a line's needs
/// staying the game's); `tally N F1,F2,…` (the first flags of the list not set yet set to 1, in its order, until N of
/// them are set: none when N are; the Nth of things alike, done in any order). Flags and values are names or numbers.
pub fn complete(d: &[u8], item: &Item) -> Result<Vec<u8>> {
    let Some(s) = Save::read(d) else { return fail("the save cannot be read") };
    if item.done(&s) {
        return fail("this line is done already");
    }
    if !item.feasible(&s) {
        return fail("this line is not available yet in this save");
    }
    if !item.can_mark() {
        return fail("what this line gives is not known");
    }
    let Some(start) = keys_start(d) else { return fail("the key list is missing") };
    let Some((mut keys, end)) = key_list(d, start) else { return fail("the key list is cut short") };
    // (the list grows by 8 bytes a key: whatever followed it would move, and a table offset pointing there would be wrong)
    if end != d.len() {
        return fail("the save has data after the key list");
    }
    // where each value sits in the table; the first pair of a hash wins, as the game reads it
    let mut place: HashMap<u32, usize> = HashMap::new();
    for (o, sec, h, _) in pairs(d) {
        if sec != KEYS_SECTION {
            place.entry(h).or_insert(o + 4);
        }
    }
    let mut out = d[..start].to_vec();
    let get = |out: &[u8], h: u32| place.get(&h).and_then(|&o| word(out, o)).unwrap_or(0);
    let set = |out: &mut Vec<u8>, h: u32, v: u32| -> Result<()> {
        let Some(&o) = place.get(&h) else { return fail(format!("the save has no value {h}")) };
        out[o..o + 4].copy_from_slice(&v.to_le_bytes());
        Ok(())
    };
    let cap = |out: &[u8], spec: &str| -> Result<u32> {
        if let Some(m) = spec.strip_prefix("max:") {
            return value(m);
        }
        let Some(spec) = spec.strip_prefix("bag:") else { return fail(format!("bad cap {spec}")) };
        let (bags, base) = spec.split_once("|base:").unwrap_or((spec, "0"));
        let mut best = None;
        for b in bags.split(',').filter(|b| !b.is_empty()) {
            let Some((h, size)) = b.split_once('=') else { return fail(format!("bad bag {b}")) };
            if get(out, value(h)?) != 0 {
                best = best.max(Some(value(size)?));
            }
        }
        match best {
            Some(b) => Ok(b),
            None => value(base),
        }
    };
    let arg = |a: &[&str], i: usize| value(a.get(i).copied().unwrap_or(""));
    let order =
        |a: &[&str], i: usize| -> Result<Vec<u32>> { a.get(i).copied().unwrap_or("").split(',').map(value).collect() };
    let rank = |o: &[u32], v: u32| o.iter().position(|x| *x == v);
    let (mut active, mut at_start) = (true, HashMap::new());
    for op in item.effects.split(';').map(str::trim).filter(|o| !o.is_empty()) {
        let a: Vec<&str> = op.split(' ').collect();
        match a[0] {
            "from" => {
                let (h, v, o) = (arg(&a, 1)?, arg(&a, 2)?, order(&a, 3)?);
                let was = *at_start.entry(h).or_insert_with(|| get(&out, h));
                active = match (rank(&o, was), rank(&o, v)) {
                    (Some(w), Some(t)) => w < t,
                    _ => true,
                };
            }
            _ if !active => {}
            "need" => {
                if !check(&read_test(op.strip_prefix("need ").unwrap_or(""))?, &s) {
                    return fail("the line before this one is not done yet: mark it first");
                }
            }
            "tally" => {
                // the flags first in the list that are not set yet, set to 1 until N of the list are (none when N are)
                let (n, flags) = read_tally(op.strip_prefix("tally ").unwrap_or(""))?;
                let mut held = flags.iter().filter(|&&f| get(&out, f) != 0).count();
                for &f in &flags {
                    if held >= n {
                        break;
                    }
                    if get(&out, f) == 0 {
                        set(&mut out, f, 1)?;
                        held += 1;
                    }
                }
            }
            "set" => set(&mut out, arg(&a, 1)?, arg(&a, 2)?)?,
            "step" => {
                let (h, v, o) = (arg(&a, 1)?, arg(&a, 2)?, order(&a, 3)?);
                let ahead = match (rank(&o, get(&out, h)), rank(&o, v)) {
                    (Some(w), Some(t)) => w < t,
                    _ => true,
                };
                if ahead {
                    set(&mut out, h, v)?;
                }
            }
            "key" => {
                let k: u64 = number(a.get(1))?;
                if !keys.contains(&k) {
                    keys.push(k);
                }
            }
            "stock" => {
                let h = arg(&a, 1)?;
                let by: i64 = number(a.get(2))?;
                let now = i64::from(get(&out, h));
                let top = i64::from(cap(&out, a.get(3).copied().unwrap_or("max:0"))?);
                let v = if by > 0 { (now + by).min(top.max(now)) } else { (now + by).max(0) };
                set(&mut out, h, v as u32)?;
            }
            "fill" => {
                let v = cap(&out, a.get(2).copied().unwrap_or("max:0"))?;
                set(&mut out, arg(&a, 1)?, v)?;
            }
            "piece" => {
                let (p, l, m) = (arg(&a, 1)?, arg(&a, 2)?, arg(&a, 3)?);
                if get(&out, p).saturating_add(1) >= 4 {
                    let max = get(&out, m).saturating_add(4);
                    set(&mut out, p, 0)?;
                    set(&mut out, m, max)?;
                    set(&mut out, l, max)?;
                } else {
                    let v = get(&out, p).saturating_add(1);
                    set(&mut out, p, v)?;
                }
            }
            "container" => {
                let (l, m) = (arg(&a, 1)?, arg(&a, 2)?);
                let max = get(&out, m).saturating_add(4);
                set(&mut out, m, max)?;
                set(&mut out, l, max)?;
            }
            "heal" => {
                let max = get(&out, arg(&a, 2)?);
                set(&mut out, arg(&a, 1)?, max)?;
            }
            "bottle" => {
                let (empty, full) = (arg(&a, 2)?, arg(&a, 3)?);
                // no empty bottle: nothing filled, the rest still done (a Big Poe is sold, its bottle empties again)
                for pair in a.get(1).copied().unwrap_or("").split(',') {
                    let Some((ok, it)) = pair.split_once(':') else { return fail(format!("bad bottle {pair}")) };
                    let (ok, it) = (value(ok)?, value(it)?);
                    if get(&out, ok) != 0 && get(&out, it) == empty {
                        set(&mut out, it, full)?;
                        break;
                    }
                }
            }
            "newbottle" => {
                // a bottle given: the first slot not held takes it, with CONTENT in it, and the bottles held grow by
                // one (as the game's own add, game_core::travel::Bottles); every slot held, the line is refused
                let (held, content) = (arg(&a, 2)?, arg(&a, 3)?);
                let mut free = None;
                for pair in a.get(1).copied().unwrap_or("").split(',') {
                    let Some((ok, it)) = pair.split_once(':') else { return fail(format!("bad bottle {pair}")) };
                    let (ok, it) = (value(ok)?, value(it)?);
                    if get(&out, ok) == 0 {
                        free = Some((ok, it));
                        break;
                    }
                }
                let Some((ok, it)) = free else { return fail("every bottle slot is held") };
                set(&mut out, ok, 1)?;
                set(&mut out, it, content)?;
                let n = get(&out, held).saturating_add(1);
                set(&mut out, held, n)?;
            }
            "upgrade" => {
                // the next level of a chain (a bag): the one after the largest held, each of its flags set to 1;
                // the largest held already, nothing
                let levels: Vec<Vec<u32>> = a
                    .get(1)
                    .copied()
                    .unwrap_or("")
                    .split(',')
                    .map(|l| l.split('&').map(value).collect::<Result<_>>())
                    .collect::<Result<_>>()?;
                let next = levels.iter().rposition(|l| get(&out, l[0]) != 0).map_or(0, |i| i + 1);
                for &f in levels.get(next).into_iter().flatten() {
                    set(&mut out, f, 1)?;
                }
            }
            other => return fail(format!("unknown effect {other}")),
        }
    }
    // sorted, as the game writes the list: a key added out of order is ignored when the save loads, and gone from the
    // next save the game writes (seen in game: a Gold Skulltula marked done was back)
    keys.sort_unstable();
    for k in keys.iter().chain([&0]) {
        out.extend(k.to_le_bytes());
    }
    match Save::read(&out) {
        Some(s) if item.done(&s) => Ok(out),
        _ => fail("the change does not read back"),
    }
}
