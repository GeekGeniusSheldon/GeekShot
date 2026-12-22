//! What the pages show, made once from the player's RomFS ([`crate::extract`]) and kept in the game's cache as JSON:
//! the flags the pages need (each by its index here), the story's chapters with the quest log's words, the groups,
//! the chests and the collectibles of each area, every text in the player's language.

use std::collections::BTreeMap;

use serde::{Deserialize, Serialize};

/// The catalog's shape: a cache of another is made again (raise it with any change to what the extract finds or how).
pub const VERSION: u32 = 11;

/// A flag's kind: which container of the game's keeps it.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    /// A switch.
    #[default]
    Bool,
    /// A counter (32 bits, signed).
    Int,
    /// One of a list of named values, kept as the value's name's hash (a chapter's step).
    Enum,
    /// A switch named by a placement's 64-bit id (a chest opened, a Gold Skulltula or a piece of heart taken).
    Bool64,
}

impl Kind {
    /// Every kind a slot's save has, in GameDataList's order.
    pub const ALL: [Kind; 4] = [Kind::Bool, Kind::Int, Kind::Enum, Kind::Bool64];

    /// Its list's name in GameDataList's `Data`.
    #[must_use]
    pub fn list_name(self) -> &'static str {
        match self {
            Kind::Bool => "Bool",
            Kind::Int => "Int",
            Kind::Enum => "Enum",
            Kind::Bool64 => "Bool64bitKey",
        }
    }
}

/// A flag the pages show or set.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct Flag {
    /// Its hash (a Bool64's: the placement's id).
    pub key: u64,
    /// Its kind.
    pub kind: Kind,
    /// Its name in the game (a Bool64's: none).
    pub name: String,
    /// A second entry the game sets with it: a Gold Skulltula's other Bool64 (its placement's id and that id 2 up or
    /// down). Either set is the flag set; a write goes to both.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub twin: Option<u64>,
    /// The chapter it is (an Enum of the story's), its index in [`Catalog::chapters`].
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub chapter: Option<usize>,
    /// Where the game uses it most ([`crate::uses`]): where it is set, else where a flow names it, else where it is
    /// read; its index in [`Catalog::places`].
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub home: Option<usize>,
    /// What sets it there (an actor's logic and its actor, a logic module): "" when it is not set there.
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub by: String,
    /// Its other places (four at most).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub also: Vec<usize>,
    /// A switch a new game starts with on (a fire that burns, a spike that stands, somebody calling for help).
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub starts_on: bool,
}

/// A step of a chapter: one of its Enum's values.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Step {
    /// Its name in the game (`Step05`, `Complete`).
    pub name: String,
    /// Its name's hash: the flag's value at this step.
    pub hash: u32,
    /// What has happened at it, in the quest log's words ("" none).
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub done: String,
    /// What to do next there, in the quest log's words ("" none).
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub next: String,
}

/// A chapter of the story (or of a side quest): an Enum flag `Step_<chapter>` with its ordered steps.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Chapter {
    /// Its flag, in [`Catalog::flags`].
    pub flag: usize,
    /// Its title in the quest log ("" none).
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub title: String,
    /// Its steps, first to last (`NotReady` .. `Complete`).
    pub steps: Vec<Step>,
}

/// A chapter a group moves: to the step it ends at (`to`), back to the one an earlier group of it ends at (`from`).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct GroupStep {
    /// The chapter, in [`Catalog::chapters`].
    pub chapter: usize,
    /// The step the group ends at.
    pub to: usize,
    /// The step it rests at not done: where an earlier group of the same chapter ends, 0 (`NotReady`) for the first.
    pub from: usize,
}

/// A chest: its "opened" flag and what it gives.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Chest {
    /// Its flag, in [`Catalog::flags`]: `IsTreasureBoxOpen.<placement id>`, or for the one model with none its Bool64.
    pub flag: usize,
    /// What it gives, by the game's actor name ("" not known).
    pub item: String,
    /// Its map's folder in `Banc/` (the area, [`Catalog::areas`]).
    pub area: String,
    /// Its map's file name without its layer and extension (`HyruleField_Child`): which of the area's maps.
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub map: String,
    /// Where it stands there (`x, y, z` in whole units): what tells two chests of one thing apart.
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub at: String,
    /// The Inventory editor's item it gives (`game_core::travel::INVENTORY_ITEMS`' name), when it is one of those.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub key: Option<String>,
    /// It matters to the story: it gives a key item or a dungeon's small key, map, compass or boss key (rupee,
    /// ammunition and seed chests do not).
    pub matters: bool,
    /// What its row gives when ticked, and takes back when unticked.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub gives: Vec<Gift>,
}

/// What a chest gives Link (its row ticked gives it, unticked takes it back).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "kind", rename_all = "camelCase")]
pub enum Gift {
    /// One of the Inventory editor's items, had or not.
    Have {
        /// Its name (`game_core::travel::INVENTORY_ITEMS`').
        item: String,
    },
    /// An amount of a counted item (ammunition, the rupees: the Inventory editor's; a business scrub's seed).
    Count {
        /// Its name.
        item: String,
        /// How many.
        n: i32,
    },
    /// A piece of heart (four make a heart).
    HeartPiece,
    /// A dungeon item (`Item_Dungeon_<SmallKey|Map|Compass|BossKey>_<dungeon>`), given as the game's own event gives
    /// it: a small key adds to the dungeon's count ever got too.
    Dungeon {
        /// Its name.
        item: String,
    },
    /// The next of an upgrade's sizes above the one Link has (unticked: the biggest he has taken back).
    Upgrade {
        /// Its sizes, smallest first (the Inventory editor's names).
        items: Vec<String>,
    },
}

/// A prize no chest gives: the switch the game sets as it hands it over, and what it gives (its row ticked gives it,
/// unticked takes it back).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Prize {
    /// Its switch, in [`Catalog::flags`].
    pub flag: usize,
    /// What it gives.
    pub gives: Vec<Gift>,
}

/// A group of the Progress page: a part of the story or a side quest.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Group {
    /// Its key (the groups' table's: `forest_temple`), what the page's texts and its kept state go by.
    pub key: String,
    /// Its label in English.
    pub label: String,
    /// Its name in the player's language, its area's, when the two are one thing (a dungeon's; "" none).
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub name: String,
    /// A side quest (else the story's).
    pub side: bool,
    /// The chapters it moves.
    pub steps: Vec<GroupStep>,
    /// Its kept switches, set done and cleared not done.
    pub flags: Vec<usize>,
    /// Its chests (in [`Catalog::chests`]): the ones that matter are opened done, closed not done.
    pub chests: Vec<usize>,
    /// The chests elsewhere that give one of its rewards (the Kokiri Sword's in the overworld, the Mirror Shield's in the
    /// maps of the child's part), opened with it.
    pub opens: Vec<usize>,
    /// What Link has after it that no chest of its gives (the Inventory editor's names).
    pub rewards: Vec<String>,
    /// Its other named flags (where Link is in its maps, a room's switches, a fight, a boss rush's records): listed with
    /// it to set by hand, never set by its switch.
    pub shown: Vec<usize>,
}

/// What a collectible is.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Collectible {
    /// A Gold Skulltula (its token).
    Skulltula,
    /// A piece of heart lying in the world.
    Heart,
}

/// A collectible placed in a map: a Gold Skulltula or a piece of heart, done once taken (its Bool64 by its placement).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Placed {
    /// Its flag, in [`Catalog::flags`].
    pub flag: usize,
    /// What it is.
    pub kind: Collectible,
    /// Its map's file name without its layer and extension (`KokiriForest_Child`): which of the area's maps.
    pub map: String,
    /// Where it is there, as a chest's ("" a reward's piece of heart, which is not lying anywhere).
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub at: String,
}

/// An area of the Collectibles page: a folder of `Banc/` (a dungeon or a place) with its chests and collectibles.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Area {
    /// Its folder in `Banc/`.
    pub folder: String,
    /// Its name in the player's language (the place names' text; the folder when it has none).
    pub name: String,
    /// Its chests, in [`Catalog::chests`].
    pub chests: Vec<usize>,
    /// Its Gold Skulltulas and pieces of heart.
    pub placed: Vec<Placed>,
}

/// A chapter that waits for another to be complete (RSDB/Challenge's `DependFlagName`): the game moves it from
/// `NotReady` to `Ready` when that one is done.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Depend {
    /// The chapter that waits, in [`Catalog::chapters`].
    pub chapter: usize,
    /// The chapter it waits for.
    pub on: usize,
    /// Its `Ready`'s step.
    pub ready: usize,
}

/// The Three Spiritual Stones (`Step_DoorOfTime`) between Impa's Step02 and Step03: the Goron Ruby's Step2_1
/// (Srep2_1_1 once told of the Zoras), the Zora Sapphire's Step2_2, both Step03. The stones' chapters complete move it,
/// as the game's own end of each does.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Stones {
    /// The Door of Time's chapter.
    pub door: usize,
    /// The Goron Ruby's chapter (`Step_Get_StoneOfFire`).
    pub fire: usize,
    /// The Zora Sapphire's (`Step_Get_StoneOfWater`).
    pub water: usize,
    /// The Door of Time's steps: Step02, Step2_1, Srep2_1_1, Step2_2, Step03 (each `None` when this game has none).
    pub step02: usize,
    /// Step2_1.
    pub step21: Option<usize>,
    /// Srep2_1_1 (the game's own spelling).
    pub srep211: Option<usize>,
    /// Step2_2.
    pub step22: Option<usize>,
    /// Step03.
    pub step03: usize,
}

/// What the pages show, made from the player's RomFS.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize, Default)]
pub struct Catalog {
    /// [`VERSION`] when it was made.
    pub version: u32,
    /// The text archive its words are from (`Mals/USen.Product.110.sarc.zs`), "" none.
    pub language: String,
    /// The flags the pages need.
    pub flags: Vec<Flag>,
    /// The chapters.
    pub chapters: Vec<Chapter>,
    /// The groups: the story's parts in order, then the side quests.
    pub groups: Vec<Group>,
    /// Every chest of every map.
    pub chests: Vec<Chest>,
    /// The areas with chests or collectibles, in the game's order of them (the groups' areas first, then the rest by
    /// folder).
    pub areas: Vec<Area>,
    /// The chapters that wait for another.
    pub depends: Vec<Depend>,
    /// The Three Spiritual Stones' steps, when this game has them.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub stones: Option<Stones>,
    /// The items the pages name (rewards, what chests give), each by its actor name: its name in the player's language.
    pub items: BTreeMap<String, String>,
    /// The other named flags of a slot's save (in [`Catalog::flags`]), no group's, chest's or collectible's: the
    /// areas seen, the events played, the talks had; the page sorts them by their names' families, to set by hand.
    #[serde(default)]
    pub rest: Vec<usize>,
    /// The places the game uses the flags at, by their files' names ([`crate::uses::place_of`]): a room's or an
    /// area's logic, a cutscene's or a talk's flow.
    #[serde(default)]
    pub places: Vec<String>,
    /// The places that are event flows (a cutscene's, a talk's, an event's), in [`Catalog::places`]; the others are
    /// logic files.
    #[serde(default)]
    pub flows: Vec<usize>,
    /// The prizes no chest gives: a mini-game's, a reward of tokens.
    #[serde(default)]
    pub prizes: Vec<Prize>,
}

impl Catalog {
    /// The chapter's step whose value is `value` (a hash), `None` when none is.
    #[must_use]
    pub fn step_of(&self, chapter: usize, value: i64) -> Option<usize> {
        let steps = &self.chapters.get(chapter)?.steps;
        steps.iter().position(|s| i64::from(s.hash) == value || i64::from(s.hash as i32) == value)
    }

    /// The JSON the game keeps in its cache.
    #[must_use]
    pub fn to_json(&self) -> String {
        serde_json::to_string(self).unwrap_or_default()
    }

    /// A cache's JSON read back: `None` when it is not one of this [`VERSION`].
    #[must_use]
    pub fn from_json(text: &str) -> Option<Catalog> {
        serde_json::from_str::<Catalog>(text).ok().filter(|c| c.version == VERSION)
    }
}
