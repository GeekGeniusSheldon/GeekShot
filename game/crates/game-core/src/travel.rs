//! Travel: the Debug tab's teleports and age switch, the destinations, the control bridge's (and the API's) queue of
//! map changes, where Link is (the map lock's map, state and numbers), the performance summary's place, and the
//! Inventory page's pouch counts.
//!
//! # How a teleport goes
//!
//! A map change in this game only runs through an event: an entrance actor asks for the `Dm_SY_BancChangeGo` event
//! with `NextBanc`, `NextStartPos` and `BootEventName` arguments, the event calls GameSystemActor's
//! ReserveBancChange, and the sequence's ChangeBancOnEvent loads the map when the event ends. The teleport sends that
//! same request ([`Traveller::teleport`]). It is asked for by the Debug tab, the control bridge, the input movie or a
//! mod, and always made at Link's next update, on the game's thread that updates him ([`crate::debug::player_update`]).
//! A request the game answers 0 and then drops (nothing reserved, no event, Link still where he was) is sent once
//! more 1.5 s later ([`dropped`]).
//!
//! The asks from other threads (the bridge, the API, the input movie) go through one queue ([`ask_teleport`],
//! [`ask_age`]): one at a time, a later ask replacing one not taken yet; what came of each is kept by its [`Ticket`]
//! ([`ticket_state`]).

use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};

use guest::GuestCtx;
use host_sys::log;

use crate::call::travel as calls;
use crate::flags::{FlagKind, GameData};
use crate::layout::travel as layout;
use crate::locations::Location;
use crate::lock;
use crate::mem;

// ---- the destinations ----

/// Where a teleport takes Link for one age: the map, the start position in it, and the event that plays on arrival.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Arrival {
    /// The map (`NextBanc`).
    pub map: &'static str,
    /// The start position in it (`NextStartPos`).
    pub start: &'static str,
    /// The event that plays on arrival (`BootEventName`).
    pub boot: &'static str,
}

/// `HrlField_HasEnteredFirstTime_Adult`: holds the clock while set and the quest that ends the first adult night
/// (`Meet_DekuTree`) is not Ready (Longshot #1064, #2636). (Not `HrlField_isFirstNightTime_Adult`, 0xf1024b60, which
/// the clock never reads.)
pub(crate) const FIRST_NIGHT_FLAG: u32 = 0x8592_aa82;

/// What [`first_night_fix`] does with the first adult night's time lock in a map.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum FirstNight {
    /// The flag is left as it is.
    Leave,
    /// The flag is cleared through the game's Bool setter.
    Clear,
    /// The flag would be cleared, but this game build has no Bool setter: left, and said once.
    NoSetter,
}

/// The rule of [`first_night_fix`], without the game: `map` the map's name, `child` Link's age (`None`: not read),
/// `set` the flag (`None`: not read), `event` whether an event plays, `setter` whether the game's Bool setter is known.
///
/// The Temple of Time's event (`Dm_TimeTemple_0055`) sets the flag when Link becomes adult, and only the arrival
/// `Dm_SY_BancChangeArrive_HyruleField_02` clears it: adult Link walking out of the Market's main gate onto the field.
/// Every other way out (a warp song, Farore's Wind, the Debug tab's teleport, a save made in the field with it set)
/// keeps the clock held for good, Hyrule Field included. So the flag is cleared anywhere but where the game keeps the
/// lock itself: the Market's maps (the Temple of Time is inside them) and the Chamber of Sages, with Link adult or
/// his age not read there. Never while an event plays (the field's arrival event clears it itself).
fn first_night_rule(map: &str, child: Option<bool>, set: Option<bool>, event: bool, setter: bool) -> FirstNight {
    if map.is_empty() || event || set != Some(true) {
        return FirstNight::Leave;
    }
    if (map.starts_with("Market") || map.starts_with("SageRoom")) && child != Some(true) {
        return FirstNight::Leave;
    }
    if setter { FirstNight::Clear } else { FirstNight::NoSetter }
}

/// The first adult night's time lock (Longshot #1064, #2636), from the map refresh: [`first_night_rule`] says where.
/// The flag is cleared through the game's own Bool setter, which queues the save's copy too (writing the live byte
/// alone left the save holding the lock, so every load needed the repair again: #2636's log). Said each time it clears;
/// a game build without the setter is said once and the flag left. `HOS_GAME_FIRST_NIGHT_FIX=0` leaves it for a run.
/// Whether it cleared the flag.
fn first_night_fix(g: &mut GuestCtx<'_>, mgr: Option<GameData>, map: &str, child: Option<bool>) -> bool {
    static ON: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    static SAID_NO_SETTER: AtomicBool = AtomicBool::new(false);
    let on = *ON.get_or_init(|| host_sys::paths::switch_on_or("HOS_GAME_FIRST_NIGHT_FIX", true));
    let Some(mgr) = mgr.filter(|_| on && !map.is_empty()) else { return false };
    let set = mgr.bool(FIRST_NIGHT_FLAG);
    let setter = Location::flags_setBool.func().is_some();
    match first_night_rule(map, child, set, set == Some(true) && event_playing(), setter) {
        FirstNight::Leave => false,
        FirstNight::NoSetter => {
            // (another game build: said, so a report's log shows why the night stayed)
            if !SAID_NO_SETTER.swap(true, Ordering::Relaxed) {
                log::info(&format!(
                    "game: the first adult night's time lock is set in {map}, but the game's Bool setter was not \
                     found: left"
                ));
            }
            false
        }
        FirstNight::Clear => {
            if mgr.set_bool_queued(g, FIRST_NIGHT_FLAG, false).is_err() {
                return false;
            }
            log::info(&format!(
                "game: cleared the first adult night's time lock (the save was in {map}, away from the Temple and the \
                 ruined Market)"
            ));
            true
        }
    }
}

/// One of the Debug tab's destinations: where it takes the child and the adult (`None`: no map for that age).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Destination {
    /// The destination's name, as the Debug tab lists it.
    pub name: &'static str,
    /// Where the child arrives.
    pub child: Option<Arrival>,
    /// Where the adult arrives.
    pub adult: Option<Arrival>,
}

impl Destination {
    /// Where Link arrives at his age.
    #[must_use]
    pub fn arrival(&self, child: bool) -> Option<Arrival> {
        if child { self.child } else { self.adult }
    }

    /// Whether `map` is this destination's map for either age.
    #[must_use]
    pub fn has_map(&self, map: &str) -> bool {
        self.child.is_some_and(|a| a.map == map) || self.adult.is_some_and(|a| a.map == map)
    }
}

const fn both(name: &'static str, child: Arrival, adult: Arrival) -> Destination {
    Destination { name, child: Some(child), adult: Some(adult) }
}

const fn at(map: &'static str, start: &'static str, boot: &'static str) -> Arrival {
    Arrival { map, start, boot }
}

/// The Debug tab's destinations, in its order (the menu's teleport names follow it; generated by
/// work/game-teleport-tools/write_destinations.py). Market (3) holds the Temple of Time.
pub const DESTINATIONS: &[Destination] = &[
    both(
        "Kokiri Forest",
        at("KokiriForest_Child", "LostWoodBridge_FrontOfHyruleField", "Dm_SY_BancChangeArrive"),
        at("KokiriForest_Adult", "LostWoodBridge_FrontOfHyruleField", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Hyrule Field",
        at("HyruleField_Child", "HyruleField_FrontOfLostWoodBridge", "Dm_SY_BancChangeArrive"),
        at("HyruleField_Adult", "HyruleField_FrontOfLostWoodBridge", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Kakariko Village",
        at("KakarikoVillage_Child", "KakarikoVillage_Entrance", "Dm_SY_BancChangeArrive_KakarikoVillage_01"),
        at("KakarikoVillage_Adult", "KakarikoVillage_Entrance", "Dm_SY_BancChangeArrive_KakarikoVillage_01"),
    ),
    both(
        "Market",
        at("Market_Child", "Market_Entrance", "Dm_SY_BancChangeArrive_Market_02"),
        at("Market_Adult", "Market_Entrance", "Dm_SY_BancChangeArrive_Market_02"),
    ),
    both(
        "Hyrule Castle",
        at("HyruleCastle", "HyruleCastle_Entrance", "Dm_SY_BancChangeArrive_HyruleCastle_01"),
        at("GanonCastle", "GanonCastleEntrance", "Dm_SY_BancChangeArrive_GanonCastle_01"),
    ),
    both(
        "Lost Woods",
        at("LostWood_Child", "LostWood_FrontOfSacredForestMeadow", "Dm_SY_BancChangeArrive_LostWood"),
        at("LostWood_Adult", "LostWood_FrontOfSacredForestMeadow", "Dm_SY_BancChangeArrive_LostWood"),
    ),
    both(
        "Sacred Forest Meadow",
        at("SacredForestMeadow_Child", "OutsideOfForestTemple", "Dm_SY_BancChangeArrive_SacredForestMeadow_01"),
        at("SacredForestMeadow_Adult", "OutsideOfForestTemple", "Dm_SY_BancChangeArrive_SacredForestMeadow_01"),
    ),
    both(
        "Lake Hylia",
        at("HyruleField_Child", "LakeHylia_FromGerudoValley", "Dm_SY_BancChangeArrive_LakeHylia_02"),
        at("HyruleField_Adult", "LakeHylia_FromGerudoValley", "Dm_SY_BancChangeArrive_LakeHylia_02"),
    ),
    both(
        "Graveyard",
        at("Graveyard_Child", "GraveYard_KakarikoSide", "Dm_SY_BancChangeArrive_Graveyard_01"),
        at("Graveyard_Adult", "GraveYard_KakarikoSide", "Dm_SY_BancChangeArrive_Graveyard_01"),
    ),
    both(
        "Death Mountain Trail",
        at("DeathMountainTrail_Child", "MountainTrail_KakarikoSide", "Dm_SY_BancChangeArrive_DeathMountainTrail_01"),
        at("DeathMountainTrail_Adult", "MountainTrail_KakarikoSide", "Dm_SY_BancChangeArrive_DeathMountainTrail_01"),
    ),
    both(
        "Death Mountain Crater",
        at("DeathMountainCrater_Child", "Crater_GoronCitySide", "DeathMountainCrater_Arrive"),
        at("DeathMountainCrater_Adult", "Crater_GoronCitySide", "DeathMountainCrater_Arrive"),
    ),
    both(
        "Goron City",
        at("GoronCity_Child", "GoronCity_MountainTrailSide", "Dm_SY_BancChangeArrive_GoronCity_01"),
        at("GoronCity_Adult", "GoronCity_MountainTrailSide", "Dm_SY_BancChangeArrive_GoronCity_01"),
    ),
    both(
        "Zora's River",
        at("ZoraRiver_Child", "ZoraRiver_Entrance", "Dm_SY_BancChangeArrive"),
        at("ZoraRiver_Adult", "ZoraRiver_Entrance", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Zora's Domain",
        at("ZoraDomain_Child", "ZoraDomain_FromZoraRiver", "Dm_SY_BancChangeArrive"),
        at("ZoraDomain_Adult", "ZoraDomain_FromZoraRiver", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Zora's Fountain",
        at("ZoraFountain_Child", "ZoraFountain_FromZoraDomain", "Dm_SY_BancChangeArrive"),
        at("ZoraFountain_Adult", "ZoraFountain_FromZoraDomain", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Gerudo Valley",
        at("GerudoValley_Child", "GerudoValley_Entrance", "FromHyruleField_ArriveGerudoValley"),
        at("GerudoValley_Adult", "GerudoValley_Entrance", "FromHyruleField_ArriveGerudoValley"),
    ),
    Destination {
        name: "Gerudo Fortress",
        child: None,
        adult: Some(at(
            "GerudoFortress_Adult",
            "GerudoFortress_FromHountedWasteland",
            "Dm_SY_BancChangeArrive_GerudoFortress_02",
        )),
    },
    both(
        "Haunted Wasteland",
        at("HountedWasteland_Child", "HountedWasteland_FromGerudoFortress", "FromGerudoFortress_ArriveWateland"),
        at("HountedWasteland_Adult", "HountedWasteland_FromGerudoFortress", "FromGerudoFortress_ArriveWateland"),
    ),
    both(
        "Desert Colossus",
        at("DesertColossus_Child", "DesertColossus_FromHountedWasteland", "Dm_SY_BancChangeArrive_DesertColossus_01"),
        at("DesertColossus_Adult", "DesertColossus_FromHountedWasteland", "Dm_SY_BancChangeArrive_DesertColossus_01"),
    ),
    both(
        "Inside the Deku Tree",
        at("InsideTheDekuTree", "Entrance", "Dm_SY_BancChangeArrive_InsideTheDekuTree_01"),
        at("InsideTheDekuTree", "Entrance", "Dm_SY_BancChangeArrive_InsideTheDekuTree_01"),
    ),
    both(
        "Dodongo's Cavern",
        at("DodongoCavern", "DodongoCavern_MountainTrailSide", "Dm_SY_BancChangeArrive"),
        at("DodongoCavern", "DodongoCavern_MountainTrailSide", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Jabu-Jabu's Belly",
        at("InsideJabuJabuBelly", "InsideJabuJabuBelly_FromZoraFountain", "Dm_SY_BancChangeArrive"),
        at("InsideJabuJabuBelly", "InsideJabuJabuBelly_FromZoraFountain", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Forest Temple",
        at("ForestTemple", "ForestTemple", "Dm_SY_BancChangeArrive"),
        at("ForestTemple", "ForestTemple", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Fire Temple",
        at("FireTemple", "FireTemple", "Dm_SY_BancChangeArrive"),
        at("FireTemple", "FireTemple", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Water Temple",
        at("WaterTemple", "WaterTemple_FromLakeHylia", "SageOfWater_Arrival_WaterTemple"),
        at("WaterTemple", "WaterTemple_FromLakeHylia", "SageOfWater_Arrival_WaterTemple"),
    ),
    both(
        "Shadow Temple",
        at("ShadowTemple", "Entrance", "ShadowTemple_Arrive"),
        at("ShadowTemple", "Entrance", "ShadowTemple_Arrive"),
    ),
    both(
        "Spirit Temple",
        at("SpiritTemple", "SpiritTemple_FromRightHand", "Dm_SY_BancChangeArrive"),
        at("SpiritTemple", "SpiritTemple_FromRightHand", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Bottom of the Well",
        at("BottomOfTheWell", "Well_KakarikoSide", "Dm_SY_BancChangeArrive"),
        at("BottomOfTheWell", "Well_KakarikoSide", "Dm_SY_BancChangeArrive"),
    ),
    both(
        "Ice Cavern",
        at("IceCavern", "IceCavern_FromZoraFountain", "SageOfWater_Arrival_IceCavern"),
        at("IceCavern", "IceCavern_FromZoraFountain", "SageOfWater_Arrival_IceCavern"),
    ),
    both(
        "Gerudo Training Ground",
        at(
            "GerudoTrainingGround",
            "GerudoTrainingGround_FromGerudoFortress",
            "FromGerudoFortress_ArriveTrainingGround",
        ),
        at(
            "GerudoTrainingGround",
            "GerudoTrainingGround_FromGerudoFortress",
            "FromGerudoFortress_ArriveTrainingGround",
        ),
    ),
    both(
        "Ganon's Castle",
        at("InsideGanonCastle", "Entrance", "Dm_SY_BancChangeArrive_InsideGanonCastle_01"),
        at("InsideGanonCastle", "Entrance", "Dm_SY_BancChangeArrive_InsideGanonCastle_01"),
    ),
    // (appended, so no destination before it moved: a bridge's `teleport to=N` and a recording's action 1000 + N keep
    // their place; the Cheats list shows it with the overworld's, [`MENU_ORDER`])
    // (Hyrule Field as Link comes out of the Market: the drawbridge's start, the benchmark's second area)
    both(
        "Hyrule Field (Market side)",
        at("HyruleField_Child", "HyruleField_FrontOfMarket", "Dm_SY_BancChangeArrive"),
        at("HyruleField_Adult", "HyruleField_FrontOfMarket", "Dm_SY_BancChangeArrive"),
    ),
];

/// The destination the age switch reloads through when Link's map is none of them: the Market (the Temple of Time is
/// in it).
pub const MARKET: usize = 3;

/// Hyrule Field as Link comes out of the Market (`HyruleField_FrontOfMarket`): the last destination, shown last of the
/// overworld's ([`MENU_ORDER`]).
pub const MARKET_SIDE_FIELD: usize = 31;

/// The destinations as a list shows them (the Cheats tab's Teleport to): each a [`DESTINATIONS`] index, the overworld's
/// first (the Market side of Hyrule Field last of them), then the dungeons'.
pub const MENU_ORDER: [usize; 32] = [
    0,
    1,
    2,
    3,
    4,
    5,
    6,
    7,
    8,
    9,
    10,
    11,
    12,
    13,
    14,
    15,
    16,
    17,
    18,
    MARKET_SIDE_FIELD,
    19,
    20,
    21,
    22,
    23,
    24,
    25,
    26,
    27,
    28,
    29,
    30,
];

/// The destination of a list's place `choice` ([`MENU_ORDER`]), `None` past its last.
#[must_use]
pub fn menu_destination(choice: usize) -> Option<usize> {
    MENU_ORDER.get(choice).copied()
}

/// A destination's maps for the child and the adult (`hos_game_destination`), `None` past the last.
#[must_use]
pub fn destination_maps(index: usize) -> Option<(Option<&'static str>, Option<&'static str>)> {
    DESTINATIONS.get(index).map(|d| (d.child.map(|a| a.map), d.adult.map(|a| a.map)))
}

/// The destination the age switch reloads the map through: the first whose map for the other age exists and whose
/// map for either age is `current`; the Market when none is.
#[must_use]
pub fn age_switch_target(current: &str, child: bool) -> usize {
    DESTINATIONS.iter().position(|d| d.arrival(!child).is_some() && d.has_map(current)).unwrap_or(MARKET)
}

// ---- why a teleport was not sent ----

/// Why a teleport or an age switch was not sent (the control bridge's and the API's reply says it).
#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum Refusal {
    /// No destination of that number.
    #[error("no such destination")]
    NoSuchDestination,
    /// The last request is less than 8 s old.
    #[error("another teleport is still in progress (one every 8 s)")]
    InProgress,
    /// The game's event manager (or one of the calls) is not there.
    #[error("the game's event manager is not there yet")]
    NoEventManager,
    /// An event plays.
    #[error("an event is playing (a cutscene, a map change's)")]
    EventPlaying,
    /// A map loads.
    #[error("a map is loading")]
    Loading,
    /// The destination has no map for the child.
    #[error("this destination has no map for the child")]
    NoChildMap,
    /// The destination has no map for the adult.
    #[error("this destination has no map for the adult")]
    NoAdultMap,
    /// No guest memory for the request's strings.
    #[error("out of memory")]
    OutOfMemory,
    /// The request's arg could not be built.
    #[error("the game's event request could not be built")]
    NotBuilt,
    /// The age switch found no `Sequence_IsChildhood`.
    #[error("Link's age is not in the game's data (Sequence_IsChildhood not found)")]
    AgeUnknown,
    /// The age switch could not write `Sequence_IsChildhood`.
    #[error("Link's age could not be written (Sequence_IsChildhood)")]
    AgeNotWritten,
    /// An input recording plays: it takes its own teleports and age switches, no others.
    #[error("an input recording is playing: its own teleports and age switches are taken")]
    RecordingPlays,
}

impl Refusal {
    /// A stable number for the refusal: 1 no such destination ... 12 a recording plays.
    #[must_use]
    pub fn code(&self) -> u32 {
        match self {
            Refusal::NoSuchDestination => 1,
            Refusal::InProgress => 2,
            Refusal::NoEventManager => 3,
            Refusal::EventPlaying => 4,
            Refusal::Loading => 5,
            Refusal::NoChildMap => 6,
            Refusal::NoAdultMap => 7,
            Refusal::OutOfMemory => 8,
            Refusal::NotBuilt => 9,
            Refusal::AgeUnknown => 10,
            Refusal::AgeNotWritten => 11,
            Refusal::RecordingPlays => 12,
        }
    }
}

/// A map change sent: the map it goes to, and whether the game's event manager took the request (0 is sometimes
/// only slow: the follow-up checks).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Sent {
    /// The map.
    pub map: &'static str,
    /// Whether the event manager answered other than 0.
    pub accepted: bool,
}

/// Whether the teleport's follow-up sends a request again.
///
/// A request is sometimes answered 0 and then dropped by the game: nothing is reserved (`Sequence_ReservedNextBanc`
/// ""), no event plays and Link is still where he was, so the map never changes and the control bridge's
/// `teleport --arrive` times out. In scripted runs on an RTX 3080 that was 6 of 159 requests, 4 of them the first one
/// a few frames after a save had loaded. Such a request is sent once more; one the game answered other than 0, one
/// under way (a map reserved, an event playing, the map loading) or arrived is left alone, and one resent already is
/// not sent a third time. `wanted`: the map the request was for (`None` when none was sent).
#[must_use]
pub fn dropped(
    reserved: &str,
    current: &str,
    wanted: Option<&str>,
    event_playing: bool,
    loading: bool,
    answer: u64,
    resent: bool,
) -> bool {
    let Some(wanted) = wanted.filter(|w| !w.is_empty()) else { return false };
    if answer != 0 || resent || event_playing || loading || !reserved.is_empty() {
        return false;
    }
    current != wanted
}

/// An age switch whose map change the game answered 0: Link's age waits until the game takes it, so that no save made
/// meanwhile holds the new age of a change the game drops.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct AgeWait {
    /// Link's new age: the child.
    child: bool,
    /// The map it goes to is the one Link was in (both ages share it): being there says nothing of the change.
    same_map: bool,
    /// A map was reserved already when it was asked for: one reserved says nothing of the change.
    reserved_before: bool,
}

// ---- the game's state, read ----

/// The game's event manager, `None` before it is made.
#[must_use]
pub fn event_manager() -> Option<u64> {
    let holder = mem::read_ptr(Location::state_eventMgr.addr(), 0)?;
    mem::read_ptr(holder, 0)
}

/// Whether an event (a cutscene, a map change's) plays: the Main sequence's "Event" test.
#[must_use]
pub fn event_playing() -> bool {
    event_manager().and_then(|e| layout::EVENT_PLAYING.read(e)).is_some_and(|v| v != 0)
}

/// Non-faulting copy variant of [`event_playing`] safe to call from non-game threads.
#[must_use]
pub fn event_playing_copied() -> bool {
    let Some(holder) = mem::copy::<u64>(Location::state_eventMgr.addr(), 0).filter(|&p| p != 0 && p & 7 == 0) else {
        return false;
    };
    let Some(e) = mem::copy::<u64>(holder, 0).filter(|&p| p != 0 && p & 7 == 0) else {
        return false;
    };
    layout::EVENT_PLAYING.copy(e).is_some_and(|v| v != 0)
}

fn child_now(mgr: Option<GameData>) -> Option<bool> {
    mgr?.bool(layout::SEQ_IS_CHILDHOOD)
}

fn text_of(mgr: Option<GameData>, hash: u32) -> String {
    mgr.and_then(|m| m.text(hash)).unwrap_or_default()
}

/// The event a teleport plays.
const TELEPORT_EVENT: &str = "Dm_SY_BancChangeGo";

// ---- the teleport's state and what Link's update does with it ----

/// A teleport sent no more often than this.
pub const TELEPORT_GAP_NS: i64 = 8_000_000_000;
/// The follow-up looks at a request this long after it was sent.
pub const TELEPORT_CHECK_NS: i64 = 1_500_000_000;

/// The last request's state, for the 8 s guard and the follow-up.
#[derive(Debug, Default)]
struct Teleport {
    requested_at: i64,
    check_at: i64,
    destination: usize,
    /// The event manager's answer to the last request.
    answer: u64,
    /// The follow-up sent this request again: not a third time.
    resent: bool,
    /// The map of the last request sent, which the follow-up checks (a later call that is refused does not cancel its
    /// retry).
    pending: Option<&'static str>,
    /// The last request is an age switch's the game answered 0, and has not taken yet.
    age_wait: Option<AgeWait>,
}

/// What Link's update keeps for travel: the teleport's state, the guest memory of its strings, and the refreshes'
/// clocks. One, owned by the Debug tab's tools ([`crate::debug`]), which hold it only on the game thread updating
/// Link.
#[derive(Debug)]
pub struct Traveller {
    last: Teleport,
    /// The request's strings (guest memory that stays): 0 until first needed.
    strings: u64,
    inventory_next: i64,
    probed: bool,
    /// The last map line logged.
    logged: String,
    map_next: i64,
    refreshes: u32,
    tokens: Option<i32>,
    pieces: Option<i32>,
    pose_last: i64,
}

impl Default for Traveller {
    fn default() -> Self {
        Self::new()
    }
}

impl Traveller {
    /// Nothing asked yet.
    #[must_use]
    pub const fn new() -> Self {
        Self {
            last: Teleport {
                requested_at: 0,
                check_at: 0,
                destination: 0,
                answer: 0,
                resent: false,
                pending: None,
                age_wait: None,
            },
            strings: 0,
            inventory_next: 0,
            probed: false,
            logged: String::new(),
            map_next: 0,
            refreshes: 0,
            tokens: None,
            pieces: None,
            pose_last: 0,
        }
    }

    /// Sends the event request that takes Link to destination `index` for his age (`game_teleport`), from his update
    /// (`actor` is his, the event's starter). What the request's answer is, is only logged and kept for the
    /// follow-up: [`Sent::accepted`].
    pub fn teleport(&mut self, g: &mut GuestCtx<'_>, actor: u64, index: usize) -> Result<Sent, Refusal> {
        self.teleport_as(g, actor, index, None)
    }

    /// [`teleport`](Self::teleport), to the map of the age `child` says, or of Link's own when `None`.
    fn teleport_as(
        &mut self,
        g: &mut GuestCtx<'_>,
        actor: u64,
        index: usize,
        child: Option<bool>,
    ) -> Result<Sent, Refusal> {
        let d = DESTINATIONS.get(index).ok_or(Refusal::NoSuchDestination)?;
        let now = host_sys::time::now_ns();
        if self.last.requested_at != 0 && now - self.last.requested_at < TELEPORT_GAP_NS {
            log::info("cheats: teleport ignored, a request is still in progress");
            return Err(Refusal::InProgress);
        }
        let events = event_manager();
        let Some(events) = events.filter(|_| calls::has_event_request()) else {
            log::info(&format!("cheats: teleport unavailable (event manager {:#x})", events.unwrap_or(0)));
            return Err(Refusal::NoEventManager);
        };
        if layout::EVENT_PLAYING.read(events).is_some_and(|v| v != 0) {
            log::info("cheats: teleport waits until the current event ends");
            return Err(Refusal::EventPlaying);
        }
        let mgr = GameData::current();
        if mgr.and_then(|m| m.bool(layout::SEQ_IS_LOADING_BANC)) == Some(true) {
            log::info("cheats: teleport ignored while a map loads");
            return Err(Refusal::Loading);
        }
        let child = child.or_else(|| child_now(mgr)).unwrap_or_else(|| {
            log::info("cheats: Sequence_IsChildhood not found, using child maps");
            true
        });
        let age = if child { "child" } else { "adult" };
        let Some(to) = d.arrival(child) else {
            log::info(&format!("cheats: teleport {index} has no {age} map"));
            return Err(if child { Refusal::NoChildMap } else { Refusal::NoAdultMap });
        };

        // The event reads its string arguments after this request returns, so they live in memory that stays.
        if self.strings == 0 {
            self.strings = host_sys::mem::sys_alloc(layout::STRINGS_SIZE, layout::STRINGS_ALIGN).unwrap_or(0);
        }
        let strings = self.strings;
        if strings == 0 {
            return Err(Refusal::OutOfMemory);
        }
        let _ = mem::write_bytes(strings, 0, &[0u8; layout::STRINGS_SIZE as usize]);
        let _ = mem::write_bytes(strings, 0, &with_nul(to.map));
        let _ = mem::write_bytes(strings, layout::STRINGS_START_AT, &with_nul(to.start));
        let _ = mem::write_bytes(strings, layout::STRINGS_BOOT_AT, &with_nul(to.boot));

        let arg = (g.sp().wrapping_sub(layout::EVENT_ARG_SIZE + layout::EVENT_ARG_GAP)) & !0xf;
        let mut ok = calls::make_arg(g, arg).is_ok();
        {
            // the event's name: the arg points at its buffer, with the buffer's capacity beside it
            let name = with_nul(TELEPORT_EVENT);
            let buf = layout::ARG_EVENT_NAME.read_ptr(arg).unwrap_or(0);
            let cap = layout::ARG_EVENT_NAME_CAP.read(arg).unwrap_or(0);
            let fits = buf != 0 && name.len() as u64 <= u64::from(cap) && mem::at(buf, 0, name.len() as u64).is_some();
            if !fits {
                ok = false;
            } else if ok {
                ok = mem::write_bytes(buf, 0, &name);
            }
        }
        ok = ok && event_arg(arg, "NextBanc", EventArg::Text(strings));
        ok = ok && event_arg(arg, "NextStartPos", EventArg::Text(strings + layout::STRINGS_START_AT));
        ok = ok && event_arg(arg, "BootEventName", EventArg::Text(strings + layout::STRINGS_BOOT_AT));
        ok = ok && event_arg(arg, "IsCheckAir", EventArg::Bool(false));
        if ok {
            // the starter actor, as OneShotEventMemberRequestEventByEventName sets it
            let _ = calls::set_link(g, arg, arg + layout::ARG_STARTER_LINK, actor);
        }
        let answer = if ok { calls::request(g, events, arg).unwrap_or(0) } else { 0 };
        // SeqOneShotRequestEvent's clean-up of the arg's two actor links
        for link in [layout::ARG_OTHER_LINK, layout::ARG_STARTER_LINK] {
            let _ = mem::write::<u64>(arg, link, layout::LINK_RELEASED);
            let _ = calls::release_link(g, arg, arg + link);
        }
        // A map-hiding area can leave this saved flag set when a debug teleport skips its exit. Only clear it once
        // the event manager takes the request; the destination may hide its own minimap. The game's Bool setter
        // queues the change for the live value and the save's copy (writing only the live byte restores the HUD until
        // the next load, but the save keeps the old hidden value).
        if ok && answer != 0 && mgr.and_then(|m| m.bool(layout::MAP_ICON_DEACTIVATE)) == Some(true) {
            let setter = Location::flags_setBool.func().is_some();
            match mgr {
                Some(m) if setter => {
                    let _ = m.set_bool_queued(g, layout::MAP_ICON_DEACTIVATE, false);
                    log::info(
                        "cheats: teleport: the area left had hidden the minimap (MapIconDeactivateByAreaActor): \
                         restore queued",
                    );
                }
                // (another game build: said, so a report's log shows why the minimap stayed away)
                _ => log::info(&format!(
                    "cheats: teleport: the area left had hidden the minimap (MapIconDeactivateByAreaActor): {} not \
                     found, left hidden",
                    if setter { "the game data manager" } else { "the game's Bool setter" }
                )),
            }
        }
        self.last.requested_at = now;
        self.last.check_at = now + TELEPORT_CHECK_NS;
        self.last.resent = false; // (a new request: the follow-up may send it once more)
        self.last.destination = index;
        self.last.pending = ok.then_some(to.map);
        self.last.answer = answer;
        self.last.age_wait = None;
        log::info(&format!(
            "cheats: teleport {age} to {} at {} (boot {}, event {TELEPORT_EVENT}, starter 1): request {}, result {answer:#x}",
            to.map,
            to.start,
            to.boot,
            if ok { "sent" } else { "not built" },
        ));
        if ok { Ok(Sent { map: to.map, accepted: answer != 0 }) } else { Err(Refusal::NotBuilt) }
    }

    /// The age switch (`game_toggle_age`): reloads Link's map for the other age through the teleport, or the Market
    /// when his map is no destination's, and flips `Sequence_IsChildhood` (what the Temple of Time's event sets) through
    /// the game's own Bool setter, so the save keeps the age too. The flag's live byte is not written here: the game
    /// drops a queued change whose value is the live one already, and the save's copy with it (Link was then the adult
    /// in play and the child at the next load). The age changes only when the game takes the
    /// map change: at once when it answers other than 0, else when the follow-up sees it under way. A map change refused
    /// or dropped changes no age, in play or in a save.
    pub fn toggle_age(&mut self, g: &mut GuestCtx<'_>, actor: u64) -> Result<Sent, Refusal> {
        let mgr = GameData::current();
        let Some((m, child)) = mgr.zip(child_now(mgr)) else {
            log::info("cheats: age toggle: Sequence_IsChildhood not found");
            return Err(Refusal::AgeUnknown);
        };
        if Location::flags_setBool.func().is_none() {
            log::info("cheats: age toggle: the game's Bool setter was not found");
            return Err(Refusal::AgeNotWritten);
        }
        let current = text_of(mgr, layout::SEQ_CURRENT_BANC);
        let target = age_switch_target(&current, child);
        let reserved_before = !text_of(mgr, layout::SEQ_RESERVED_NEXT_BANC).is_empty();
        log::info(&format!(
            "cheats: age toggle: {} -> {}, reloading via destination {target} (current map \"{current}\")",
            if child { "child" } else { "adult" },
            if child { "adult" } else { "child" },
        ));
        let sent = self.teleport_as(g, actor, target, Some(!child)).inspect_err(|_| {
            log::info("cheats: age toggle not made, the map change was not requested");
        })?;
        if sent.accepted {
            return if Self::set_age(g, m, !child) { Ok(sent) } else { Err(Refusal::AgeNotWritten) };
        }
        self.last.age_wait = Some(AgeWait { child: !child, same_map: current == sent.map, reserved_before });
        Ok(sent)
    }

    /// Link's age queued through the game's Bool setter (an age switch's, its map change taken). Whether it could be.
    fn set_age(g: &mut GuestCtx<'_>, m: GameData, child: bool) -> bool {
        let set = m.set_bool_queued(g, layout::SEQ_IS_CHILDHOOD, child).is_ok();
        if !set {
            log::info("cheats: age toggle: could not write Sequence_IsChildhood, the map change is under way");
        }
        set
    }

    /// An age switch whose map change the game answered 0: Link's age is changed once the change is seen under way (its
    /// map reserved). Each update, so before the map has loaded. A wait older than the 8 s guard ends, its request not
    /// sent again: the player paused meanwhile, and may have loaded another save.
    fn age_taken(&mut self, g: &mut GuestCtx<'_>) {
        let Some(wait) = self.last.age_wait else { return };
        if host_sys::time::now_ns() - self.last.requested_at >= TELEPORT_GAP_NS {
            self.last.age_wait = None;
            self.last.check_at = 0;
            Self::age_kept(Some(wait));
            return;
        }
        let Some(m) = GameData::current() else { return };
        let reserved = !wait.reserved_before
            && self.last.pending.is_some_and(|p| p == text_of(Some(m), layout::SEQ_RESERVED_NEXT_BANC));
        if reserved {
            self.last.age_wait = None;
            let _ = Self::set_age(g, m, wait.child);
        }
    }

    /// The teleport's follow-up (`game_teleport_followup`), 1.5 s after a request: one the game dropped is sent once
    /// more, the 8 s guard aside, so the control bridge's wait for the map sees it arrive. An age switch's that is not
    /// sent again, or is dropped again, leaves Link the age he is.
    pub fn followup(&mut self, g: &mut GuestCtx<'_>, actor: u64) {
        self.age_taken(g);
        if self.last.check_at == 0 || host_sys::time::now_ns() < self.last.check_at {
            return;
        }
        self.last.check_at = 0;
        let mgr = GameData::current();
        let next = text_of(mgr, layout::SEQ_RESERVED_NEXT_BANC);
        let current = text_of(mgr, layout::SEQ_CURRENT_BANC);
        let playing = event_playing();
        let loading = mgr.and_then(|m| m.bool(layout::SEQ_IS_LOADING_BANC)).unwrap_or(false);
        log::info(&format!(
            "cheats: teleport check: reserved \"{next}\", current \"{current}\", event playing {}",
            u8::from(playing)
        ));
        let t = &self.last;
        if dropped(&next, &current, t.pending, playing, loading, t.answer, t.resent) {
            let pending = t.pending.unwrap_or_default();
            log::info(&format!(
                "cheats: teleport to {pending} dropped by the game (answered 0, nothing reserved, no event): \
                 sending it again"
            ));
            self.last.requested_at = 0;
            let destination = self.last.destination;
            let wait = self.last.age_wait.take();
            let sent = self.teleport_as(g, actor, destination, wait.map(|w| w.child));
            self.last.resent = true; // (teleport set it for a new request: this one is the same)
            match sent {
                Ok(sent) if sent.accepted => {
                    if let (Some(wait), Some(m)) = (wait, mgr) {
                        let _ = Self::set_age(g, m, wait.child);
                    }
                }
                Ok(_) => self.last.age_wait = wait,
                Err(why) => {
                    log::info(&format!("cheats: teleport to {pending}: not sent again: {why}"));
                    Self::age_kept(wait);
                }
            }
        } else if let Some(wait) = self.last.age_wait.take() {
            if !wait.same_map && self.last.pending == Some(current.as_str()) {
                // (Link is at the other age's map: it was taken between two updates)
                if let Some(m) = mgr {
                    let _ = Self::set_age(g, m, wait.child);
                }
            } else if playing || loading || !next.is_empty() {
                // (an event plays, a map loads or one is reserved: perhaps it, so looked at once more)
                self.last.age_wait = Some(wait);
                self.last.check_at = host_sys::time::now_ns() + TELEPORT_CHECK_NS;
            } else {
                Self::age_kept(Some(wait));
            }
        }
    }

    /// An age switch's map change the game dropped: said, as Link's age stays.
    fn age_kept(wait: Option<AgeWait>) {
        if let Some(wait) = wait {
            log::info(&format!(
                "cheats: age toggle: the map change was dropped by the game: Link stays the {}",
                if wait.child { "adult" } else { "child" },
            ));
        }
    }

    /// The Inventory page's counts, wallet cap and Link's age for the Debug tab, twice a second, published for the menu
    /// ([`inventory`]); the map line logged when Link's map or age changes (where a log's problem happened: the bug
    /// report's "Where in the game" reads the last such line); and once, the inventory probe.
    pub fn refresh_inventory(&mut self, g: &mut GuestCtx<'_>, now: i64) {
        if now < self.inventory_next {
            return;
        }
        self.inventory_next = now + 500_000_000;
        let rupee_cap = rupee_cap();
        let rupees = rupee_cap.and_then(|_| rupee_balance());
        let counts = INVENTORY_ITEMS
            .iter()
            .map(|&name| if name == RUPEE_ITEM { rupees } else { item_count(g, name) })
            .collect::<Vec<_>>();
        // (a save's counts read: the first item's is known)
        let loaded = counts.first().copied().flatten().is_some();
        let mgr = GameData::current();
        let child = child_now(mgr);
        // (Link's age for the Debug tab's Switch age row, none with no save loaded: Sequence_IsChildhood)
        let age = if loaded { child.map(Age::of_child) } else { None };
        let mut inventory = lock(&INVENTORY);
        *inventory = Inventory { counts, rupee_cap, age, read: inventory.read + 1 };
        drop(inventory);
        if !loaded && !self.logged.is_empty() {
            // back at the title or the file select: the summary's time there is not the last map's
            self.logged.clear();
            let mut p = lock(&PERF);
            p.map.clear();
            p.pose = None;
        }
        if loaded && let Some(map) = mgr.and_then(|m| m.text(layout::SEQ_CURRENT_BANC)).filter(|m| !m.is_empty()) {
            let age = match child {
                Some(true) => "child",
                Some(false) => "adult",
                None => "age not known",
            };
            first_night_fix(g, mgr, &map, child);
            let line = format!("{map} ({age})");
            if line != self.logged {
                log::info(&format!("map: {line}"));
                let mut p = lock(&PERF);
                p.map.clone_from(&line);
                // (the pose is of the map before: the next update of Link's gives this one's; the turf's place is this
                // map's already, `turf_actor` earlier in this update)
                p.pose = None;
                self.logged = line;
            }
        }
        if !self.probed && pouch_count(g, "Item_DekuSeed").is_some() {
            // (each editor value, then the other pouch spellings: several short lines, the log cuts long ones)
            self.probed = true;
            let total = INVENTORY_ITEMS.len() + INVENTORY_PROBES.len();
            let mut line = String::new();
            for i in 0..total {
                let (name, count) = if let Some(name) = INVENTORY_ITEMS.get(i) {
                    (*name, item_count(g, name))
                } else {
                    let name = INVENTORY_PROBES[i - INVENTORY_ITEMS.len()];
                    (name, pouch_count(g, name))
                };
                line.push_str(&format!(" {name}={}", count.unwrap_or(-1)));
                if line.len() > 300 || i + 1 == total {
                    log::info(&format!("cheats: inventory probe:{line}"));
                    line.clear();
                }
            }
        }
    }

    /// Where Link is, every 250 ms, for the control bridge's thread, the input movie and the Discord status
    /// (`game_map_refresh`): his map (the last one known: it stays through loads and menus, where Link is not
    /// updated), whether an event plays, a map loads, he is the child, and his numbers. His Gold Skulltula tokens and
    /// pieces of heart are counted by a call into the game, so every 2 s, and handed to the player service too.
    pub fn refresh_map(&mut self, g: &mut GuestCtx<'_>, now: i64) {
        if now < self.map_next {
            return;
        }
        self.map_next = now + 250_000_000;
        let mgr = GameData::current();
        let Some(map) = mgr.and_then(|m| m.text(layout::SEQ_CURRENT_BANC)).filter(|m| !m.is_empty()) else {
            return;
        };
        // (a flag not found reads as the game's getter wrote it: not loading, the adult)
        let situation = Situation {
            event: event_playing(),
            loading: mgr.and_then(|m| m.bool(layout::SEQ_IS_LOADING_BANC)).unwrap_or(false),
            child: child_now(mgr).unwrap_or(false),
        };
        let number = |hash: u32| {
            mgr.and_then(|m| m.number(FlagKind::Int, hash)).filter(|v| (0..100_000).contains(v)).map(|v| v as i32)
        };
        let max_life = number(layout::PLAYER_MAX_LIFE);
        if self.refreshes.is_multiple_of(8) {
            // (the Gold Skulltula tokens, as the Inventory page counts them; the pieces of heart he found: from those
            // he holds, 0-3, his most life and the boss containers he took)
            self.tokens = pouch_count(g, "Item_Token_Gold");
            let containers = heart_containers_taken();
            self.pieces = heart_pieces_total(max_life, containers, pouch_count(g, "Obj_Heart_Piece"));
            crate::player::progress(
                self.tokens.and_then(|n| u32::try_from(n).ok()),
                self.pieces.and_then(|n| u32::try_from(n).ok()),
            );
        }
        self.refreshes = self.refreshes.wrapping_add(1);
        let stats = Stats {
            life: number(layout::PLAYER_LIFE),
            max_life,
            rupees: number(layout::PLAYER_RUPEES),
            tokens: self.tokens,
            pieces: self.pieces,
        };
        *lock(&WHERE) = Where { map, situation: Some(situation), stats };
    }

    /// The performance summary's pose (`game_perf_pose`): Link's position and the gameplay camera's yaw and pitch, at
    /// most every 250 ms while the summary tracks ([`perf_tracking`]); no game memory is read while it does not. While
    /// an event plays there is no pose (the event's camera keeps its authored angle), nor for a value no place or
    /// view has (a stray read).
    pub fn perf_pose(&mut self, actor: u64) {
        if !PERF_ON.load(Ordering::Relaxed) {
            return;
        }
        let now = host_sys::time::now_ns();
        if now - self.pose_last < PERF_POSE_EVERY_NS {
            return;
        }
        self.pose_last = now;
        // (camera zero's view is the gameplay one only while it is that type, as the flight and the free camera check)
        let pose = (!event_playing())
            .then(crate::debug::gameplay_view)
            .flatten()
            .filter(|&view| crate::debug::is_gameplay_view(view))
            .and_then(crate::debug::camera_angles)
            .and_then(|(yaw, pitch)| {
                let pos = read_pos(actor)?;
                Some([pos[0], pos[1], pos[2], yaw, pitch])
            });
        lock(&PERF).pose = pose.map(|p| (p, now));
    }

    /// Link's position for the renderer's simulated turf (#2772, `game_turf_actor_position`): at each of his updates,
    /// whatever the camera; none for a value no place has (a stray read).
    pub fn turf_actor(actor: u64) {
        lock(&PERF).turf = read_pos(actor).map(|pos| (pos, host_sys::time::now_ns()));
    }
}

/// Link's last position, for the simulated turf (#2772); `None` before the first map line, and once the title's screen
/// or the file select has been seen since his last update (he never updates there). It holds while his updates stop in
/// play (`game.pause()` under a photo mod's camera, #4375; a load): the turf is round him only while the camera is near
/// it.
#[must_use]
pub fn turf_actor_position() -> Option<[f32; 3]> {
    let p = lock(&PERF);
    let (pos, at) = p.turf.filter(|_| !p.map.is_empty())?;
    crate::menus::title_seen_ns().is_none_or(|title| title <= at).then_some(pos)
}

fn with_nul(s: &str) -> Vec<u8> {
    let mut b = s.as_bytes().to_vec();
    b.push(0);
    b
}

/// Link's position, when every coordinate is a place (finite, within 1e6).
fn read_pos(actor: u64) -> Option<[f32; 3]> {
    let mut pos = [0f32; 3];
    for (i, p) in pos.iter_mut().enumerate() {
        *p = mem::read::<f32>(actor, layout::ACTOR_POS + 4 * i as u64).filter(|v| v.is_finite() && v.abs() <= 1e6)?;
    }
    Some(pos)
}

/// One argument of an event request's arg: a string's pointer (which the request does not copy) or a bool.
#[derive(Debug, Clone, Copy)]
enum EventArg {
    Text(u64),
    Bool(bool),
}

/// Adds one argument to the request's arg at `arg`, as `QueryBancChangeEventRequestArg` fills them: `false` when the
/// arg is full or the name does not fit its entry's buffer.
fn event_arg(arg: u64, name: &str, value: EventArg) -> bool {
    let capacity = layout::ARG_CAPACITY.read(arg).unwrap_or(0);
    let count = layout::ARG_COUNT.read(arg).unwrap_or(0);
    if count >= capacity {
        return false;
    }
    let Some(entries) = layout::ARG_ENTRIES.read(arg) else { return false };
    let entry = entries.wrapping_add(u64::from(count) * layout::ARG_ENTRY_SIZE);
    let buf = layout::ENTRY_NAME.read_ptr(entry).unwrap_or(0);
    let cap = layout::ENTRY_NAME_CAP.read(entry).unwrap_or(0);
    let name = with_nul(name);
    if buf == 0 || name.len() as u64 > u64::from(cap) || !mem::write_bytes(buf, 0, &name) {
        return false;
    }
    let (kind, written) = match value {
        EventArg::Bool(b) => (layout::ARG_BOOL, layout::ENTRY_VALUE_BOOL.write(entry, u8::from(b))),
        EventArg::Text(p) => (layout::ARG_STRING, layout::ENTRY_VALUE.write(entry, p)),
    };
    written && layout::ENTRY_TYPE.write(entry, kind) && layout::ARG_COUNT.write(arg, count + 1)
}

// ---- the queue of map changes asked from other threads (the control bridge, the API, the input movie) ----

/// An ask's number: what came of it is read by it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct Ticket(pub i32);

/// What was asked.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Ask {
    /// A teleport to the destination of that number.
    Teleport(usize),
    /// The age switch, to the adult (`true`) or the child. The age wanted is checked when it is taken (the asker's
    /// sample of Link's age can be old): Link already that age, nothing is done.
    Age {
        /// The adult wanted.
        adult: bool,
    },
}

/// What came of an ask that was taken.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Outcome {
    /// The map change was sent: the map it goes to, and whether the game's event manager took the request.
    Sent {
        /// The map.
        map: String,
        /// The event manager's answer was not 0.
        accepted: bool,
    },
    /// Not sent, and why.
    Refused(Refusal),
    /// (The age switch) Link was that age already: nothing done.
    AlreadyThatAge,
}

impl Outcome {
    /// The outcome of a teleport or age switch made.
    #[must_use]
    pub fn of(r: Result<Sent, Refusal>) -> Self {
        match r {
            Ok(s) => Outcome::Sent { map: s.map.to_owned(), accepted: s.accepted },
            Err(why) => Outcome::Refused(why),
        }
    }
}

/// Where an ask is (`hos_game_teleport_result`'s answer).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TicketState {
    /// Not taken yet, or being taken.
    Waiting,
    /// Taken, and what came of it.
    Done(Outcome),
    /// Replaced by a later ask, or cancelled (or no such ticket).
    Gone,
}

/// The queue: one ask waiting at most (a later one replaces it), the one being taken, and the last one done.
#[derive(Debug, Default)]
struct BridgeQueue {
    asked: Option<Ask>,
    ticket: i32,
    /// The ticket taken by Link's update and not done yet (not replaced meanwhile).
    taking: i32,
    done: Option<(i32, Outcome)>,
}

impl BridgeQueue {
    const fn new() -> Self {
        Self { asked: None, ticket: 0, taking: 0, done: None }
    }

    fn ask(&mut self, a: Ask) -> Ticket {
        self.ticket = self.ticket.wrapping_add(1).max(1);
        self.asked = Some(a);
        Ticket(self.ticket)
    }

    fn state(&self, t: Ticket) -> TicketState {
        match &self.done {
            Some((done, outcome)) if *done == t.0 => TicketState::Done(outcome.clone()),
            // (taking 0 is none taken: no ticket is 0)
            _ if (self.taking != 0 && self.taking == t.0) || (self.ticket == t.0 && self.asked.is_some()) => {
                TicketState::Waiting
            }
            _ => TicketState::Gone,
        }
    }

    fn cancel(&mut self, t: Ticket) {
        if self.ticket == t.0 {
            self.asked = None;
        }
    }

    fn take(&mut self) -> Option<(Ticket, Ask)> {
        let a = self.asked.take()?;
        self.taking = self.ticket;
        Some((Ticket(self.ticket), a))
    }

    fn finish(&mut self, t: Ticket, outcome: Outcome) {
        self.done = Some((t.0, outcome));
        self.taking = 0;
    }
}

static BRIDGE: Mutex<BridgeQueue> = Mutex::new(BridgeQueue::new());
/// Whether an ask waits: Link's every update reads this one word, not the lock.
static BRIDGE_ASKED: AtomicBool = AtomicBool::new(false);

fn ask(a: Ask) -> Ticket {
    let mut q = lock(&BRIDGE);
    let t = q.ask(a);
    BRIDGE_ASKED.store(true, Ordering::Release);
    t
}

/// Asks for a teleport to destination `index` (`hos_game_teleport_ask`), taken at Link's next update in play; `None`
/// for no such destination. A later ask replaces one not taken yet.
pub fn ask_teleport(index: usize) -> Option<Ticket> {
    (index < DESTINATIONS.len()).then(|| ask(Ask::Teleport(index)))
}

/// Asks for the age switch to the adult (`true`) or the child (`hos_game_age_ask`), as a teleport is asked.
pub fn ask_age(adult: bool) -> Ticket {
    ask(Ask::Age { adult })
}

/// Where an ask is (`hos_game_teleport_result`).
#[must_use]
pub fn ticket_state(t: Ticket) -> TicketState {
    lock(&BRIDGE).state(t)
}

/// Drops an ask not taken yet (`hos_game_teleport_cancel`: the asker gave up waiting; it is not taken later behind
/// its back).
pub fn cancel(t: Ticket) {
    let mut q = lock(&BRIDGE);
    q.cancel(t);
    if q.asked.is_none() {
        BRIDGE_ASKED.store(false, Ordering::Release);
    }
}

/// The ask waiting, taken (Link's update): it stays "waiting" to the asker until [`finish`].
pub(crate) fn take() -> Option<(Ticket, Ask)> {
    if !BRIDGE_ASKED.load(Ordering::Acquire) {
        return None;
    }
    let mut q = lock(&BRIDGE);
    BRIDGE_ASKED.store(false, Ordering::Release);
    q.take()
}

/// What came of an ask taken.
pub(crate) fn finish(t: Ticket, outcome: Outcome) {
    lock(&BRIDGE).finish(t, outcome);
}

// ---- where Link is: the map lock's ----

/// Whether an event plays, a map loads, Link is the child, as last read.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Situation {
    /// An event (a cutscene, a map change's) plays.
    pub event: bool,
    /// A map loads.
    pub loading: bool,
    /// Link is the child.
    pub child: bool,
}

/// Link's numbers, each `None` when not known.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Stats {
    /// His life, in quarter hearts.
    pub life: Option<i32>,
    /// His most life, in quarter hearts.
    pub max_life: Option<i32>,
    /// His rupees.
    pub rupees: Option<i32>,
    /// His Gold Skulltula tokens.
    pub tokens: Option<i32>,
    /// The pieces of heart he found in all.
    pub pieces: Option<i32>,
}

#[derive(Debug, Default)]
struct Where {
    map: String,
    situation: Option<Situation>,
    stats: Stats,
}

static WHERE: Mutex<Where> = Mutex::new(Where { map: String::new(), situation: None, stats: STATS_NONE });
const STATS_NONE: Stats = Stats { life: None, max_life: None, rupees: None, tokens: None, pieces: None };

/// The map Link was last seen in (`hos_game_current_map`), `None` before any.
#[must_use]
pub fn current_map() -> Option<String> {
    let w = lock(&WHERE);
    (!w.map.is_empty()).then(|| w.map.clone())
}

/// Whether an event plays, a map loads, Link is the child, with the map (`hos_game_state`); `None` before any.
#[must_use]
pub fn situation() -> Option<Situation> {
    lock(&WHERE).situation
}

/// Link's numbers, with the map (`hos_game_stats`, the Discord status's); `None` before any.
#[must_use]
pub fn stats() -> Option<Stats> {
    let w = lock(&WHERE);
    w.situation.map(|_| w.stats)
}

// ---- the pieces of heart ----

/// The boss heart containers there are (one in each of the eight dungeons with a boss).
pub const HEART_CONTAINERS: i32 = 8;

/// The pieces of heart found in all (`heart_pieces_total`), from Link's most life in quarter hearts, the boss
/// containers he has taken and the pieces he holds (0 to 3): `4 * (hearts - 3 - containers) + held`. `None` when one
/// is not known or they do not add up.
#[must_use]
pub fn heart_pieces_total(max_life: Option<i32>, containers: Option<i32>, held: Option<i32>) -> Option<i32> {
    let (max_life, containers, held) = (max_life?, containers?, held?);
    if max_life < 12 || max_life % 4 != 0 || !(0..=HEART_CONTAINERS).contains(&containers) || !(0..=3).contains(&held) {
        return None;
    }
    Some(4 * (max_life / 4 - 3 - containers) + held).filter(|t| (0..=99).contains(t))
}

/// The boss containers Link has taken, as a mod counts them (`player.provideStat("heartContainers")`, the system mod
/// Heart containers'), -1 while none gives it.
static HEART_CONTAINERS_TAKEN: AtomicI32 = AtomicI32::new(-1);

/// The boss containers Link has taken, as a mod gives them (any thread; the map refresh reads it every 2 s): `None`
/// while no mod gives them, so the pieces of heart are not known. A count outside 0 to 8 is not taken.
pub fn set_heart_containers_taken(taken: Option<i32>) {
    let v = taken.filter(|n| (0..=HEART_CONTAINERS).contains(n)).unwrap_or(-1);
    HEART_CONTAINERS_TAKEN.store(v, Ordering::Relaxed);
}

/// The boss containers Link has taken, as a mod gave them last ([`set_heart_containers_taken`]).
#[must_use]
pub fn heart_containers_taken() -> Option<i32> {
    Some(HEART_CONTAINERS_TAKEN.load(Ordering::Relaxed)).filter(|&n| n >= 0)
}

// ---- the Inventory page's counts ----

/// The Inventory page's items by their pouch names, in the menu's order (gpu/vk/game_cheat_items.h's `GAME_ITEM`s: an
/// edit's action names an item by its place here). The pouch names come from the game's own event flows and actor
/// packs.
pub const INVENTORY_ITEMS: &[&str] = &[
    // Equipment
    "Weapon_Sword_Kokiri",
    "Weapon_Sword_Master",
    "Weapon_Sword_Giant",
    "Weapon_Sword_Biggoron",
    "Weapon_Shield_Deku",
    "Weapon_Shield_Hylian",
    "Weapon_Shield_Mirror",
    "Armor_Adult_Goron",
    "Armor_Adult_Zora",
    "Armor_Adult_HeavyBoot",
    "Armor_Adult_HoverBoot",
    // Items
    "Item_DekuStick",
    "Item_DekuNut",
    "Item_Bomb",
    "Item_Bombchu",
    "Weapon_Range_SlingShot",
    "Item_DekuSeed",
    "Weapon_Range_Bow",
    "Item_Arrow_Normal",
    "Item_Arrow_Fire",
    "Item_Arrow_Ice",
    "Item_Arrow_Light",
    "Item_DinFire",
    "Item_FaroreWind",
    "Item_NayruLove",
    "Item_Ocarina_Fairy",
    "Item_Ocarina_Time",
    "Item_Hookshot",
    "Item_Longshot",
    "Item_Boomerang",
    "Item_GlassTruth",
    "Item_MagicBean",
    "Item_Hammer",
    "Item_Bottle",
    "Item_ZeldaLetter",
    // Masks
    "Armor_Child_Mask_Keaton",
    "Armor_Child_Mask_Skull",
    "Armor_Child_Mask_Spooky",
    "Armor_Child_Mask_Bunny",
    "Armor_Child_Mask_Goron",
    "Armor_Child_Mask_Zora",
    "Armor_Child_Mask_Gerudo",
    "Armor_Child_Mask_Truth",
    // Upgrades
    "Item_Gauntlet_Goron",
    "Armor_Adult_Gauntlet_Silver",
    "Armor_Adult_Gauntlet_Gold",
    "Item_Scale_Silver",
    "Item_Scale_Gold",
    "Item_BombBag_Small",
    "Item_BombBag_Medium",
    "Item_BombBag_Large",
    "Item_Quiver_Small",
    "Item_Quiver_Medium",
    "Item_Quiver_Large",
    "Item_BulletBag_Small",
    "Item_BulletBag_Medium",
    "Item_BulletBag_Large",
    "Item_Wallet_Medium",
    "Item_Wallet_Large",
    "Item_FairyBless_MP",
    "Item_FairyBless_MPDouble",
    "Item_FairyBless_DefenseDouble",
    // Quest
    "Item_Stone_Forest",
    "Item_Stone_Fire",
    "Item_Stone_Water",
    "Item_Medal_Forest",
    "Item_Medal_Fire",
    "Item_Medal_Water",
    "Item_Medal_Shadow",
    "Item_Medal_Spirit",
    "Item_Medal_Light",
    "Item_Melody_ZeldaLullaby",
    "Item_Melody_EponaSong",
    "Item_Melody_SariaSong",
    "Item_Melody_SunSong",
    "Item_Melody_TimeSong",
    "Item_Melody_StormSong",
    "Item_Melody_ForestMinuet",
    "Item_Melody_FireBolero",
    "Item_Melody_WaterSerenade",
    "Item_Melody_ShadowNocturne",
    "Item_Melody_SpiritRequiem",
    "Item_Melody_LightPrelude",
    "Item_AgonyStone",
    "Item_Token_Gerudo",
    "Item_Token_Gold",
    // More Upgrades (after the rest: an item's place is in its edits' codes, so new items go last)
    "Item_StickBag_Small",
    "Item_StickBag_Medium",
    "Item_StickBag_Large",
    "Item_NutBag_Small",
    "Item_NutBag_Medium",
    "Item_NutBag_Large",
    RUPEE_ITEM,
];

/// Live rupee counter (`PlayerStatus.CurrentRupee`, Debug -> Cheats -> More Upgrades, #2717).
pub const RUPEE_ITEM: &str = "PlayerStatus.CurrentRupee";

/// The wallet's size as the game sets it (`PlayerStatus.MaxRupee`, #3475), or `None` when it is not set (0 before the
/// game gives a wallet) or cannot be read: the edit is refused rather than guessed.
pub fn rupee_cap() -> Option<i32> {
    GameData::current()?
        .number(FlagKind::Int, crate::layout::player::FLAG_MAX_RUPEES)
        .filter(|&w| w > 0)
        .and_then(|w| i32::try_from(w).ok())
}

/// The live rupee balance, within the counter's valid range.
pub(crate) fn rupee_balance() -> Option<i32> {
    GameData::current()?
        .number(FlagKind::Int, crate::layout::player::FLAG_RUPEES)
        .and_then(|v| i32::try_from(v).ok())
        .filter(|&v| (0..100_000).contains(&v))
}

/// Other spellings the game might use for the same items: logged once with the counts, for checking
/// (`GAME_CHEAT_ITEM_PROBES`).
pub const INVENTORY_PROBES: &[&str] = &[
    "Item_Sword_Kokiri",
    "Item_Sword_Giant",
    "Item_Sword_Biggoron",
    "Item_Shield_Mirror",
    "Item_Range_Bow",
    "Item_Range_SlingShot",
    "Weapon_Range_Hookshot",
    "Weapon_Range_Longshot",
    "Weapon_Boomerang",
    "Weapon_Hammer",
    "Item_HeavyBoot",
    "Item_HoverBoot",
    "Item_Mask_Keaton",
    "Item_Gauntlet_Silver",
    "Armor_GlassTruth",
    "Armor_Child_GlassTruth",
    "Armor_Adult_GlassTruth",
    "Armor_Child_Gauntlet_Goron",
    "Item_Wallet_Small",
];

/// Link's age.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Age {
    /// The child.
    Child,
    /// The adult.
    Adult,
}

impl Age {
    /// The age of `Sequence_IsChildhood`'s value.
    #[must_use]
    pub const fn of_child(child: bool) -> Self {
        if child { Age::Child } else { Age::Adult }
    }
}

/// The Inventory page's counts (by [`INVENTORY_ITEMS`]' order, `None` not known), wallet cap, and Link's age for the
/// Switch age row (`None`: no save loaded), as Link's update last read them.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Inventory {
    /// Each item's count.
    pub counts: Vec<Option<i32>>,
    /// The wallet cap sampled with the rupee count.
    pub rupee_cap: Option<i32>,
    /// Link's age.
    pub age: Option<Age>,
    /// Which read of them this is, counted from 1 (0: none yet).
    pub read: u64,
}

static INVENTORY: Mutex<Inventory> = Mutex::new(Inventory { counts: Vec::new(), rupee_cap: None, age: None, read: 0 });

/// The Inventory page's counts, wallet cap and Link's age as last read (the C's
/// `rx_option_set(GAME_CHEAT_ITEM_BASE + i, ...)` and `GAME_CHEAT_AGE_ID`: the menu reads these now).
#[must_use]
pub fn inventory() -> Inventory {
    lock(&INVENTORY).clone()
}

/// A learned song's flag (a saved `IsGet.<actor>` Bool), by its pouch name; `None` for an item that is no song.
#[must_use]
pub fn song_flag(name: &str) -> Option<u32> {
    layout::SONG_FLAGS.iter().find(|(n, _)| *n == name).map(|&(_, h)| h)
}

/// A mask's other spelling. Masks share one slot (the Happy Mask Shop lends one at a time): the game takes
/// `Item_Mask_X` when adding one and may keep it as `Armor_Child_Mask_X`, so both spellings count.
#[must_use]
pub fn mask_alias(name: &str) -> Option<String> {
    name.strip_prefix("Armor_Child_Mask_").map(|x| format!("Item_Mask_{x}"))
}

/// How many of one pouch content Link holds (the item service's count), `None` when not known.
pub(crate) fn pouch_count(g: &mut GuestCtx<'_>, name: &str) -> Option<i32> {
    crate::items::pouch_count(g, name)
}

/// One pouch content added (`delta > 0`) or removed through the item service: the event's status, `None` when the
/// pouch is not ready.
pub(crate) fn pouch_change(g: &mut GuestCtx<'_>, name: &str, delta: i32) -> Option<i32> {
    crate::items::pouch_change(g, name, delta)
}

/// Ammunition and the bags that hold it, smallest first. The game keeps as many as the largest bag held holds and
/// clamps an add past it, so with no bag an add does nothing (the Debug tab's amounts stayed 0: #871, #2335). Seen in
/// the game: a Bomb Bag given comes with 20 bombs (the bigger ones 30, 40; Bombchus need one too), a Bullet Bag with 30
/// seeds, a Quiver with 30 arrows (40, 50); the smallest Deku Stick or Nut Bag comes empty (it holds 10 sticks, 20
/// nuts), the bigger ones filled (20 sticks, 30 nuts).
pub const AMMO_BAGS: &[(&str, [&str; 3])] = &[
    ("Item_DekuStick", ["Item_StickBag_Small", "Item_StickBag_Medium", "Item_StickBag_Large"]),
    ("Item_DekuNut", ["Item_NutBag_Small", "Item_NutBag_Medium", "Item_NutBag_Large"]),
    ("Item_Bomb", ["Item_BombBag_Small", "Item_BombBag_Medium", "Item_BombBag_Large"]),
    ("Item_Bombchu", ["Item_BombBag_Small", "Item_BombBag_Medium", "Item_BombBag_Large"]),
    ("Item_DekuSeed", ["Item_BulletBag_Small", "Item_BulletBag_Medium", "Item_BulletBag_Large"]),
    ("Item_Arrow_Normal", ["Item_Quiver_Small", "Item_Quiver_Medium", "Item_Quiver_Large"]),
];

/// A removal of `-delta` cut to what Link holds (`held`, `None` not known): the game refuses one of more, whole
/// (status 3: Bombchus -3 with 2 held stayed 2). An add is as it is.
#[must_use]
pub fn removal_cut(delta: i32, held: Option<i32>) -> i32 {
    match held {
        Some(h) if delta < 0 && h >= 0 && -delta > h => -h,
        _ => delta,
    }
}

/// The weapons that shoot ammunition, and it: the Fairy Bow and the Fairy Slingshot. Unlocked with none of its bags
/// held, every arrow or seed picked up after stayed 0 (#2416), so a weapon added gives its smallest bag first, as the
/// game's chest does.
pub const WEAPON_AMMO: &[(&str, &str)] =
    &[("Weapon_Range_Bow", "Item_Arrow_Normal"), ("Weapon_Range_SlingShot", "Item_DekuSeed")];

/// The bags that hold `name`, smallest first ([`AMMO_BAGS`]): its own for ammunition, its ammunition's for a weapon
/// that shoots it ([`WEAPON_AMMO`]), `None` for anything else.
#[must_use]
pub fn bags_of(name: &str) -> Option<&'static [&'static str; 3]> {
    let ammo = WEAPON_AMMO.iter().find(|(weapon, _)| *weapon == name).map_or(name, |&(_, ammo)| ammo);
    AMMO_BAGS.iter().find(|(a, _)| *a == ammo).map(|(_, bags)| bags)
}

/// The bag an add of ammunition `name`, or of a weapon that shoots it, needs first: the smallest of its bags, when none
/// of them is held (`counts`, each bag's count in [`bags_of`]' order, `None` not known; with none known, none is
/// given). `None` for anything else.
#[must_use]
pub fn bag_needed(name: &str, counts: [Option<i32>; 3]) -> Option<&'static str> {
    let bags = bags_of(name)?;
    let known = counts.iter().any(Option::is_some);
    let held = counts.iter().any(|c| c.is_some_and(|n| n > 0));
    (known && !held).then_some(bags[0])
}

/// Adds or removes ammunition or any other pouch content (the C's pouch add): the event's status, `None` when
/// nothing was sent. An add of ammunition, or of the weapon that shoots it, with none of its bags held gives the
/// smallest bag first (the add alone would be clamped to nothing), then the add, which the game applies after it. A removal is cut to what Link holds
/// ([`removal_cut`]).
pub(crate) fn pouch_add(g: &mut GuestCtx<'_>, name: &str, delta: i32) -> Option<i32> {
    let delta = if delta < 0 { removal_cut(delta, pouch_count(g, name)) } else { delta };
    if delta == 0 {
        return None;
    }
    if delta > 0
        && let Some(bags) = bags_of(name)
    {
        let counts = bags.map(|b| pouch_count(g, b));
        if let Some(bag) = bag_needed(name, counts) {
            let status = pouch_change(g, bag, 1).unwrap_or(-1);
            log::info(&format!("cheats: {name} needs a bag: gave {bag} first (event status {status})"));
        }
    }
    pouch_change(g, name, delta)
}

// ---- bottles ----

/// Bottles. The game keeps them in five slots, not as a pouch content: its count by name reads 0 for `Item_Bottle`,
/// `Weapon_Bottle` and every `Item_Bottle_*` with bottles held, and it refuses the removal of one (status 3), so the
/// Empty Bottle row showed 0 and Left did nothing (#803, #2335). Slot X (A to E) is the struct
/// `PlayerStatus.AssignableItem.BottleInfo.BottleX`: the Bool `.IsValid` (a bottle is there) and the Enum `.BottleItem`
/// (what is in it, by the hash of its name: Empty, RedPotion, GreenPotion, BluePotion, BlueFire, Fish, Letter, BigPoe,
/// Poe, Bug, Fairy, MaxMilk, HalfMilk; Empty while no bottle is there too). Seen in the game: `Item_Bottle` +1 (the add,
/// which stays the game's own) set BottleA's IsValid, then BottleB's, each with Empty, and added 1 to
/// [`BOTTLES_HELD`], which the HUD reads to show the bottle button (at 1 or more).
/// `PlayerStatus.AssignableItem.Child` and `.Adult` (Enum) name the item on the item button for each age, a bottle by
/// its slot ("BottleB").
pub const BOTTLE_ITEM: &str = "Item_Bottle";
/// The bottles' slots.
pub const BOTTLE_SLOTS: [&str; 5] = ["BottleA", "BottleB", "BottleC", "BottleD", "BottleE"];
/// An Int whose name is not known: the bottles held.
pub const BOTTLES_HELD: u32 = 0x8a5e_eacf;
/// The item buttons' Enums (each age's), naming the item on it, a bottle by its slot.
pub(crate) const ITEM_BUTTONS: [&str; 2] = ["PlayerStatus.AssignableItem.Child", "PlayerStatus.AssignableItem.Adult"];

/// The five slots: a bottle there, what is in it (the hash of its name), and the slot it was in when read (`None`:
/// none, taken).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Bottles {
    /// A bottle in each slot.
    pub valid: [bool; 5],
    /// What each holds.
    pub item: [u32; 5],
    /// The slot each came from.
    pub from: [Option<usize>; 5],
}

fn name_hash(name: &str) -> u32 {
    crate::flags::hash(name.as_bytes())
}

fn bottle_flag(slot: usize, member: &str) -> u32 {
    name_hash(&format!("PlayerStatus.AssignableItem.BottleInfo.{}.{member}", BOTTLE_SLOTS[slot]))
}

impl Bottles {
    /// The five slots as the game has them: `None` when no save is loaded (no such flags).
    #[must_use]
    pub fn read(mgr: GameData) -> Option<Self> {
        let mut b = Bottles { valid: [false; 5], item: [0; 5], from: [None; 5] };
        for i in 0..BOTTLE_SLOTS.len() {
            b.valid[i] = mgr.bool(bottle_flag(i, "IsValid"))?;
            b.item[i] = u32::try_from(mgr.number(FlagKind::Enum, bottle_flag(i, "BottleItem"))?).ok()?;
            b.from[i] = Some(i);
        }
        Some(b)
    }

    /// The empty bottles held.
    #[must_use]
    pub fn empty(&self) -> i32 {
        let empty = name_hash("Empty");
        (0..5).filter(|&i| self.valid[i] && self.item[i] == empty).count() as i32
    }

    /// The slots with no bottle.
    #[must_use]
    pub fn free(&self) -> i32 {
        self.valid.iter().filter(|v| !**v).count() as i32
    }

    /// Takes up to `n` empty bottles, one at a time: the last empty one goes, and the last bottle held moves into its
    /// slot, so the bottles held stay the first slots (the game gives the next bottle the first slot not held). How
    /// many were taken.
    pub fn take(&mut self, n: i32) -> i32 {
        let empty = name_hash("Empty");
        let mut taken = 0;
        while taken < n {
            let (mut last, mut hole) = (None, None);
            for i in 0..5 {
                if self.valid[i] {
                    last = Some(i);
                    if self.item[i] == empty {
                        hole = Some(i);
                    }
                }
            }
            let (Some(hole), Some(last)) = (hole, last) else { break };
            self.item[hole] = self.item[last];
            self.from[hole] = self.from[last];
            self.valid[last] = false;
            self.item[last] = empty;
            self.from[last] = None;
            taken += 1;
        }
        taken
    }
}

/// Left on the Empty Bottle row: `n` empty bottles taken ([`Bottles::take`]) and written with the game's setters, which
/// the next save keeps: each slot changed, an item button that named a bottle moved or taken (to its new slot, or Empty:
/// no item), and the bottles held, lowered by as many (not below 0). How many were taken, `None` when nothing was
/// written for want of a save or a setter.
pub(crate) fn bottles_remove(g: &mut GuestCtx<'_>, n: i32) -> Option<i32> {
    let missing = [
        (Location::flags_setBool, "the game's Bool setter"),
        (Location::flags_setEnum, "the game's Enum setter"),
        (Location::flags_addInt, "the game's Int adder"),
    ]
    .into_iter()
    .find(|(l, _)| l.func().is_none())
    .map(|(_, what)| what);
    let mgr = GameData::current();
    let (Some(mgr), None) = (mgr, missing) else {
        log::info(&format!("cheats: bottles: {} not found", missing.unwrap_or("the game data manager")));
        return None;
    };
    let was = Bottles::read(mgr)?;
    let mut now = was;
    let taken = now.take(n);
    let mut failed: Option<String> = None;
    let mut fail = |r: Result<(), crate::flags::FlagError>| {
        if let Err(e) = r {
            failed.get_or_insert(e.to_string());
        }
    };
    if taken > 0 {
        for i in 0..5 {
            if now.item[i] != was.item[i] {
                fail(mgr.set_enum_queued(g, bottle_flag(i, "BottleItem"), now.item[i]));
            }
            if now.valid[i] != was.valid[i] {
                fail(mgr.set_bool_queued(g, bottle_flag(i, "IsValid"), now.valid[i]));
            }
        }
        for button in ITEM_BUTTONS {
            let Some(on) = mgr.number(FlagKind::Enum, name_hash(button)) else { continue };
            let Some(i) = (0..5).find(|&i| on == i64::from(name_hash(BOTTLE_SLOTS[i]))) else { continue };
            // (where slot i's bottle is now)
            let to = (0..5).find(|&j| now.valid[j] && now.from[j] == Some(i));
            if to != Some(i) {
                fail(mgr.set_enum_queued(g, name_hash(button), name_hash(to.map_or("Empty", |j| BOTTLE_SLOTS[j]))));
            }
        }
    }
    let held = mgr.number(FlagKind::Int, BOTTLES_HELD).unwrap_or(0);
    if taken > 0 && held > 0 {
        fail(mgr.add_int_queued(g, BOTTLES_HELD, -(held.min(i64::from(taken)) as i32)));
    }
    let line: String =
        (0..5).map(|i| if now.valid[i] { char::from(b'A' + now.from[i].unwrap_or(0) as u8) } else { '.' }).collect();
    log::info(&format!(
        "cheats: bottles: took {taken} empty of {n} asked (slots now {line}, by the slot each came from; bottles held \
         before {held}){}",
        failed.as_ref().map(|f| format!(", stopped: {f}")).unwrap_or_default()
    ));
    failed.is_none().then_some(taken)
}

/// An Inventory page item's count (`game_item_count`): a song's learned flag (0 or 1), the empty bottles held (the
/// bottles' slots: [`Bottles`]), a mask under either spelling (the larger), any other its pouch count; `None` when not
/// known.
pub fn item_count(g: &mut GuestCtx<'_>, name: &str) -> Option<i32> {
    if name == RUPEE_ITEM {
        return rupee_cap().and_then(|_| rupee_balance());
    }
    if let Some(song) = song_flag(name) {
        return GameData::current().and_then(|m| m.bool(song)).map(i32::from);
    }
    if name == BOTTLE_ITEM
        && let Some(b) = GameData::current().and_then(Bottles::read)
    {
        return Some(b.empty());
    }
    let n = pouch_count(g, name);
    match mask_alias(name) {
        Some(alias) => n.max(pouch_count(g, &alias)),
        None => n,
    }
}

// ---- the performance summary's place ----

/// Link's pose is read at most this often while the summary tracks.
pub const PERF_POSE_EVERY_NS: i64 = 250_000_000;
/// A pose not set for this long is no pose: Link isn't updating (the title, the file select, a reset, a load).
pub const PERF_POSE_STALE_NS: i64 = 1_000_000_000;

#[derive(Debug)]
struct Perf {
    /// The map line ("<map> (<age>)"), "" while no save is loaded.
    map: String,
    /// Link's position and the camera's yaw and pitch, and when.
    pose: Option<([f32; 5], i64)>,
    /// Link's last position, for the simulated turf (#2772: [`turf_actor_position`]), and when.
    turf: Option<([f32; 3], i64)>,
}

static PERF: Mutex<Perf> = Mutex::new(Perf { map: String::new(), pose: None, turf: None });
static PERF_ON: AtomicBool = AtomicBool::new(false);

/// The performance summary's place: the map line, and Link's pose when it is fresh and for that map.
#[derive(Debug, Clone, PartialEq)]
pub struct PerfPlace {
    /// The map Link is in and his age ("" while no save is loaded).
    pub map: String,
    /// Link's x, y, z, and the gameplay camera's yaw and pitch in radians (yaw 0 toward +z, pi/2 toward +x;
    /// pitch positive looking up).
    pub pose: Option<[f32; 5]>,
}

/// The performance summary's place (`hos_perf_info`'s game part; the version and the movie's numbers are the host's).
#[must_use]
pub fn perf_place() -> PerfPlace {
    let now = host_sys::time::now_ns();
    let p = lock(&PERF);
    let pose = p.pose.filter(|&(_, when)| !p.map.is_empty() && now - when < PERF_POSE_STALE_NS).map(|(pose, _)| pose);
    PerfPlace { map: p.map.clone(), pose }
}

/// Whether the opt-in performance sample tracks Link's pose (`hos_perf_tracking`); off clears it.
pub fn perf_tracking(on: bool) {
    PERF_ON.store(on, Ordering::Relaxed);
    if !on {
        lock(&PERF).pose = None;
    }
}

// ---- the input movie's run-time playback ----

/// What a run-time playback does before it starts (the input movie's `movie_prep_step`, at Link's update): it takes
/// Link to the recording's age and map first.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Prep {
    /// A load or an event: wait for its end.
    Wait,
    /// Link is there (his map, when known): the start is after his next update.
    There(Option<String>),
    /// Link is the other age: the age switch first.
    SwitchAge {
        /// Link is the child now.
        child_now: bool,
    },
    /// Link is on another map: the teleport there first.
    Teleport {
        /// The map he is on.
        from: String,
    },
}

/// The next step of a run-time playback's preparation, from where Link is: `want_child` the recording's age (`None`
/// either), `start_map` its first map.
#[must_use]
pub fn prep_step(want_child: Option<bool>, start_map: &str) -> Prep {
    let Some(s) = situation() else { return Prep::Wait };
    if s.event || s.loading {
        return Prep::Wait;
    }
    let map = current_map();
    if want_child.is_some_and(|w| w != s.child) {
        return Prep::SwitchAge { child_now: s.child };
    }
    match map {
        Some(m) if m != start_map => Prep::Teleport { from: m },
        m => Prep::There(m),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    #[test]
    fn the_first_nights_lock_is_cleared_away_from_the_temple_and_the_ruined_market() {
        use FirstNight::{Clear, Leave, NoSetter};
        let adult = Some(false);
        let rule = |map, child, set| first_night_rule(map, child, set, false, true);
        // (the field: where players were stuck, the lock kept by every way in but the Market's gate)
        assert_eq!(rule("HyruleField_Adult", adult, Some(true)), Clear, "Hyrule Field as adult");
        assert_eq!(rule("HyruleField_Child", adult, Some(true)), Clear, "Hyrule Field (the child's map name)");
        assert_eq!(rule("Kakariko_Adult", adult, Some(true)), Clear, "another map");
        assert_eq!(rule("HyruleField_Adult", None, Some(true)), Clear, "the field, the age not read");
        // (the game's own lock: the Temple of Time is inside the Market's maps, and the Chamber of Sages)
        assert_eq!(rule("Market_Adult", adult, Some(true)), Leave, "the ruined Market as adult");
        assert_eq!(rule("Market_Child", adult, Some(true)), Leave, "the Market's other map as adult");
        assert_eq!(rule("SageRoom", adult, Some(true)), Leave, "the Chamber of Sages as adult");
        assert_eq!(rule("Market_Adult", None, Some(true)), Leave, "the Market, the age not read");
        assert_eq!(rule("Market_Child", Some(true), Some(true)), Clear, "the Market as a child");
        // (nothing to clear, or nowhere)
        assert_eq!(rule("HyruleField_Adult", adult, Some(false)), Leave, "the flag already clear");
        assert_eq!(rule("HyruleField_Adult", adult, None), Leave, "the flag not read");
        assert_eq!(rule("", adult, Some(true)), Leave, "no map");
        // (an event plays: the field's arrival event clears it itself)
        assert_eq!(first_night_rule("HyruleField_Adult", adult, Some(true), true, true), Leave, "an event");
        // (another game build: no setter, so nothing is written)
        assert_eq!(first_night_rule("HyruleField_Adult", adult, Some(true), false, false), NoSetter, "no setter");
        assert_eq!(first_night_rule("Market_Adult", adult, Some(true), false, false), Leave, "no setter, the Market");
        // (the flag's real name: #2298 called it HrlField_isFirstNightTime_Adult, another Bool the clock never reads)
        assert_eq!(crate::flags::hash(b"HrlField_HasEnteredFirstTime_Adult"), FIRST_NIGHT_FLAG);
        assert_ne!(crate::flags::hash(b"HrlField_isFirstNightTime_Adult"), FIRST_NIGHT_FLAG);
    }

    #[test]
    fn links_place_for_the_turf_holds_while_the_game_is_paused_and_goes_at_the_title() {
        const LINK: u64 = 0x8_1000_0000;
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        fake::reset();
        fake::set_now(5_000_000_000);
        crate::menus::forget_screens();
        fake::map(LINK, 0x1000);
        for (i, v) in [3.0f32, 4.0, -5.0].into_iter().enumerate() {
            fake::write_u32(LINK + layout::ACTOR_POS + 4 * i as u64, v.to_bits());
        }
        lock(&PERF).map = "HyruleField_Child (child)".into();
        Traveller::turf_actor(LINK);
        assert_eq!(turf_actor_position(), Some([3.0, 4.0, -5.0]));
        // (game.pause() under a photo mod's camera: his updates stop for as long as the mod holds it, #4375)
        fake::advance(60_000_000_000);
        assert_eq!(turf_actor_position(), Some([3.0, 4.0, -5.0]), "a minute with no update");
        // (its pause menu's screen, updating meanwhile, is not the title)
        crate::menus::note_screen(crate::layout::menus::PAUSE_SCREEN_VTABLE);
        assert_eq!(turf_actor_position(), Some([3.0, 4.0, -5.0]), "the pause menu");
        // (back at the title or the file select: Link never updates there, so nothing clears the map; no place, also
        // once the title's movie has stopped its screen's updates; then a save loaded, his place again from his first
        // update, one at the very time of the title's last included)
        crate::menus::note_screen(crate::layout::menus::TITLE_SCREEN_VTABLE);
        assert_eq!(turf_actor_position(), None, "the title");
        fake::advance(60_000_000_000);
        assert_eq!(turf_actor_position(), None, "the title's movie");
        crate::menus::note_screen(crate::layout::menus::TITLE_SCREEN_VTABLE);
        Traveller::turf_actor(LINK);
        assert_eq!(turf_actor_position(), Some([3.0, 4.0, -5.0]), "in play again");
        // (before the first map line: no place)
        lock(&PERF).map.clear();
        assert_eq!(turf_actor_position(), None, "no map");
        lock(&PERF).turf = None;
        crate::menus::forget_screens();
    }

    #[test]
    fn the_destinations_are_the_menus() {
        assert_eq!(DESTINATIONS.len(), 32);
        assert_eq!(DESTINATIONS[MARKET].name, "Market");
        assert_eq!(destination_maps(16), Some((None, Some("GerudoFortress_Adult"))), "the fortress has no child map");
        assert_eq!(destination_maps(4), Some((Some("HyruleCastle"), Some("GanonCastle"))));
        assert_eq!(destination_maps(32), None);
        assert_eq!(DESTINATIONS[MARKET_SIDE_FIELD].name, "Hyrule Field (Market side)");
        // (the list shows each destination once, the Market side after Desert Colossus)
        let mut shown = MENU_ORDER.to_vec();
        shown.sort_unstable();
        assert_eq!(shown, (0..DESTINATIONS.len()).collect::<Vec<_>>());
        assert_eq!(DESTINATIONS[menu_destination(18).unwrap()].name, "Desert Colossus");
        assert_eq!(menu_destination(19), Some(MARKET_SIDE_FIELD));
        assert_eq!(DESTINATIONS[menu_destination(20).unwrap()].name, "Inside the Deku Tree");
        assert_eq!(menu_destination(32), None);
        for d in DESTINATIONS {
            for a in [d.child, d.adult].into_iter().flatten() {
                // (each string fits its 128 bytes of the request's block, its NUL included)
                assert!(a.map.len() < 128 && a.start.len() < 128 && a.boot.len() < 128, "{}", d.name);
            }
        }
    }

    /// The destinations before the Market side of Hyrule Field was added keep their numbers: a bridge's `teleport to=N`
    /// and a recording's action 1000 + N made before take Link where they did.
    #[test]
    fn old_destination_numbers_keep_their_places() {
        let before = [
            "Kokiri Forest",
            "Hyrule Field",
            "Kakariko Village",
            "Market",
            "Hyrule Castle",
            "Lost Woods",
            "Sacred Forest Meadow",
            "Lake Hylia",
            "Graveyard",
            "Death Mountain Trail",
            "Death Mountain Crater",
            "Goron City",
            "Zora's River",
            "Zora's Domain",
            "Zora's Fountain",
            "Gerudo Valley",
            "Gerudo Fortress",
            "Haunted Wasteland",
            "Desert Colossus",
            "Inside the Deku Tree",
            "Dodongo's Cavern",
            "Jabu-Jabu's Belly",
            "Forest Temple",
            "Fire Temple",
            "Water Temple",
            "Shadow Temple",
            "Spirit Temple",
            "Bottom of the Well",
            "Ice Cavern",
            "Gerudo Training Ground",
            "Ganon's Castle",
        ];
        for (i, name) in before.iter().enumerate() {
            assert_eq!(DESTINATIONS[i].name, *name, "destination {i}");
        }
        assert_eq!(MARKET_SIDE_FIELD, before.len(), "the new one is after them");
    }

    #[test]
    fn the_age_switch_reloads_the_map_or_the_market() {
        assert_eq!(age_switch_target("KokiriForest_Child", true), 0);
        assert_eq!(age_switch_target("HyruleCastle", true), 4, "the castle's adult map is Ganon's");
        assert_eq!(age_switch_target("GerudoFortress_Adult", false), MARKET, "the fortress has no child map");
        assert_eq!(age_switch_target("", true), MARKET);
        assert_eq!(age_switch_target("SomewhereElse", false), MARKET);
        // (the first destination with the map: Hyrule Field's, not Lake Hylia's, which shares it)
        assert_eq!(age_switch_target("HyruleField_Adult", false), 1);
    }

    #[test]
    fn only_a_dropped_request_is_sent_again() {
        let m = Some("Market_Child");
        assert!(dropped("", "KokiriForest_Child", m, false, false, 0, false));
        assert!(!dropped("", "Market_Child", m, false, false, 0, false), "arrived");
        assert!(!dropped("Market_Child", "KokiriForest_Child", m, false, false, 0, false), "reserved: under way");
        assert!(!dropped("", "KokiriForest_Child", m, true, false, 0, false), "an event plays");
        assert!(!dropped("", "KokiriForest_Child", m, false, true, 0, false), "loading");
        assert!(!dropped("", "KokiriForest_Child", m, false, false, 0x80, false), "taken, only slow");
        assert!(!dropped("", "KokiriForest_Child", m, false, false, 0, true), "not a third time");
        assert!(!dropped("", "KokiriForest_Child", None, false, false, 0, false), "nothing sent");
        assert!(!dropped("", "KokiriForest_Child", Some(""), false, false, 0, false));
    }

    #[test]
    fn the_pieces_of_heart_add_up() {
        assert_eq!(heart_pieces_total(Some(12), Some(0), Some(0)), Some(0));
        assert_eq!(heart_pieces_total(Some(20), Some(1), Some(3)), Some(4 + 3));
        assert_eq!(heart_pieces_total(Some(13), Some(0), Some(0)), None, "not whole hearts");
        assert_eq!(heart_pieces_total(Some(12), Some(1), Some(0)), None, "fewer than none");
        assert_eq!(heart_pieces_total(Some(80), Some(9), Some(0)), None, "nine containers");
        assert_eq!(heart_pieces_total(Some(80), None, Some(0)), None);
    }

    #[test]
    fn a_mods_count_of_the_containers_is_taken_in_range() {
        // (the one test that sets it: the count is shared by every test thread)
        set_heart_containers_taken(Some(5));
        assert_eq!(heart_containers_taken(), Some(5));
        set_heart_containers_taken(Some(9));
        assert_eq!(heart_containers_taken(), None, "nine containers: not taken");
        set_heart_containers_taken(Some(8));
        set_heart_containers_taken(None);
        assert_eq!(heart_containers_taken(), None, "no mod gives it");
    }

    #[test]
    fn the_queue_keeps_one_ask_and_its_outcome() {
        let mut q = BridgeQueue::new();
        let first = q.ask(Ask::Teleport(2));
        let second = q.ask(Ask::Age { adult: true });
        assert_eq!(q.state(first), TicketState::Gone, "replaced by a later ask");
        assert_eq!(q.state(second), TicketState::Waiting);
        assert_eq!(q.take(), Some((second, Ask::Age { adult: true })));
        assert_eq!(q.take(), None);
        assert_eq!(q.state(second), TicketState::Waiting, "being taken");
        let third = q.ask(Ask::Teleport(5));
        q.finish(second, Outcome::AlreadyThatAge);
        assert_eq!(q.state(second), TicketState::Done(Outcome::AlreadyThatAge));
        q.cancel(third);
        assert_eq!(q.state(third), TicketState::Gone);
        assert_eq!(q.take(), None, "a cancelled ask is not taken");
        assert_eq!(q.state(Ticket(0)), TicketState::Gone);
    }

    #[test]
    fn ammunition_gets_its_smallest_bag_first_and_a_removal_is_cut_to_what_is_held() {
        assert_eq!(bag_needed("Item_Bomb", [Some(0), Some(0), Some(0)]), Some("Item_BombBag_Small"));
        assert_eq!(bag_needed("Item_Bombchu", [Some(0), Some(1), Some(0)]), None, "a bag is held");
        assert_eq!(bag_needed("Item_DekuStick", [Some(0), None, None]), Some("Item_StickBag_Small"));
        assert_eq!(bag_needed("Item_Arrow_Normal", [None, None, None]), None, "nothing known: no bag given");
        assert_eq!(bag_needed("Item_Hookshot", [Some(0), Some(0), Some(0)]), None, "no ammunition");
        // (#2416: the Fairy Bow and the Fairy Slingshot unlocked with no bag: every arrow or seed picked up after stayed 0)
        assert_eq!(bag_needed("Weapon_Range_Bow", [Some(0), Some(0), Some(0)]), Some("Item_Quiver_Small"), "the Bow");
        assert_eq!(bag_needed("Weapon_Range_SlingShot", [Some(0), None, None]), Some("Item_BulletBag_Small"));
        assert_eq!(bag_needed("Weapon_Range_Bow", [Some(0), Some(1), Some(0)]), None, "a Quiver is held");
        assert_eq!(removal_cut(-3, Some(2)), -2);
        assert_eq!(removal_cut(-3, Some(5)), -3);
        assert_eq!(removal_cut(-3, None), -3);
        assert_eq!(removal_cut(4, Some(0)), 4);
        for (_, bags) in AMMO_BAGS {
            for bag in bags {
                assert!(INVENTORY_ITEMS.contains(bag), "{bag} is on the inventory page");
            }
        }
        for (weapon, ammo) in WEAPON_AMMO {
            assert!(INVENTORY_ITEMS.contains(weapon) && bags_of(ammo).is_some(), "{weapon} shoots {ammo}");
        }
    }

    #[test]
    fn an_empty_bottle_taken_moves_the_last_bottle_into_its_slot() {
        let empty = name_hash("Empty");
        let fish = name_hash("Fish");
        let mut b = Bottles {
            valid: [true, true, true, false, false],
            item: [empty, fish, empty, empty, empty],
            from: [Some(0), Some(1), Some(2), Some(3), Some(4)],
        };
        assert_eq!(b.empty(), 2);
        assert_eq!(b.take(1), 1);
        assert_eq!(b.valid, [true, true, false, false, false], "the last empty one went");
        assert_eq!(b.take(5), 1);
        assert_eq!(b.valid, [true, false, false, false, false]);
        assert_eq!((b.item[0], b.from[0]), (fish, Some(1)), "the fish moved into the first slot");
        assert_eq!(b.take(1), 0, "a bottle with something in it stays");
    }

    #[test]
    fn songs_and_masks_are_counted_their_way() {
        assert_eq!(song_flag("Item_Melody_SunSong"), Some(0x165d_d1ad));
        assert_eq!(song_flag("Item_Bomb"), None);
        assert_eq!(mask_alias("Armor_Child_Mask_Keaton").as_deref(), Some("Item_Mask_Keaton"));
        assert_eq!(mask_alias("Item_Bomb"), None);
        assert!(INVENTORY_ITEMS.contains(&"Item_DekuSeed"));
        for (song, _) in layout::SONG_FLAGS {
            assert!(INVENTORY_ITEMS.contains(&song), "{song}");
        }
    }

    #[test]
    fn an_event_argument_is_added_at_the_count() {
        fake::reset();
        const ARG: u64 = 0x8000_0000;
        let entries = ARG + 0x100;
        let name_buf = ARG + 0x400;
        fake::map(ARG, 0x1000);
        fake::write_u32(ARG + layout::ARG_CAPACITY.offset(), 2);
        fake::write_u64(ARG + layout::ARG_ENTRIES.offset(), entries);
        fake::write_u32(ARG + layout::ARG_COUNT.offset(), 1);
        let second = entries + layout::ARG_ENTRY_SIZE;
        fake::write_u64(second + layout::ENTRY_NAME.offset(), name_buf);
        fake::write_u32(second + layout::ENTRY_NAME_CAP.offset(), 9);
        assert!(event_arg(ARG, "NextBanc", EventArg::Text(0x1234)));
        assert_eq!(fake::read(name_buf, 9), b"NextBanc\0");
        assert_eq!(fake::read(second + layout::ENTRY_VALUE.offset(), 8), 0x1234u64.to_le_bytes());
        assert_eq!(fake::read(second + layout::ENTRY_TYPE.offset(), 4), layout::ARG_STRING.to_le_bytes());
        assert_eq!(fake::read(ARG + layout::ARG_COUNT.offset(), 4), 2u32.to_le_bytes());
        assert!(!event_arg(ARG, "IsCheckAir", EventArg::Bool(false)), "full");
    }

    #[test]
    fn a_name_that_does_not_fit_is_refused() {
        fake::reset();
        const ARG: u64 = 0x8000_0000;
        fake::map(ARG, 0x1000);
        fake::write_u32(ARG + layout::ARG_CAPACITY.offset(), 4);
        fake::write_u64(ARG + layout::ARG_ENTRIES.offset(), ARG + 0x100);
        fake::write_u64(ARG + 0x100 + layout::ENTRY_NAME.offset(), ARG + 0x400);
        fake::write_u32(ARG + 0x100 + layout::ENTRY_NAME_CAP.offset(), 8);
        assert!(!event_arg(ARG, "NextBanc", EventArg::Text(1)), "9 bytes with its NUL");
        assert_eq!(fake::read(ARG + layout::ARG_COUNT.offset(), 4), [0; 4]);
    }

    #[test]
    fn a_teleport_without_the_event_manager_is_refused() {
        fake::reset();
        crate::locations::fake::reset();
        let mut t = Traveller::new();
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(t.teleport(&mut g, 0, 99), Err(Refusal::NoSuchDestination));
        assert_eq!(t.teleport(&mut g, 0, 0), Err(Refusal::NoEventManager));
        assert!(fake::log_lines().iter().any(|(_, l)| l == "cheats: teleport unavailable (event manager 0x0)"));
        assert_eq!(Refusal::NoEventManager.to_string(), "the game's event manager is not there yet");
    }

    /// The age switch's game: Link's age as the game's data holds it (the value in play and the save's copy after it),
    /// the game's Bool setter (its change waits for the game's next update), and an event manager that takes the map
    /// change. `playing`: an event plays, so the map change is refused.
    struct AgeGame {
        entry: u64,
        /// What the event manager answers, and whether the age was already queued at its last request.
        answer: std::rc::Rc<std::cell::Cell<u64>>,
        queued_first: std::rc::Rc<std::cell::Cell<bool>>,
        queued: std::rc::Rc<std::cell::Cell<Option<bool>>>,
        requests: std::rc::Rc<std::cell::Cell<u32>>,
    }

    impl AgeGame {
        const SP: u64 = 0x8400_8000;
        const VALUE: u64 = 0x16;
        const SAVED: u64 = 0x17;
        const TEXTS: u64 = 0x8006_0000;

        fn new(child: bool, playing: bool, setter: bool) -> Self {
            const MGR: u64 = 0x8000_0000;
            const TABLE: u64 = 0x8001_0000;
            const ENTRIES: u64 = 0x8002_0000;
            const HOLDERS: u64 = 0x8003_0000;
            const EVENTS: u64 = 0x8004_0000;
            fake::reset();
            crate::locations::fake::reset();
            for at in [MGR, TABLE, ENTRIES, HOLDERS, EVENTS, Self::TEXTS] {
                fake::map(at, 0x2000);
            }
            // (the map Link is in and the one reserved: no text yet)
            let t = FlagKind::Text.container();
            fake::write_u32(MGR + t.at + 8, 2);
            fake::write_u64(MGR + t.at + 16, Self::TEXTS);
            fake::write_u64(MGR + t.at + 24, Self::TEXTS + 0x800);
            fake::write_u32(MGR + t.at + 36, 4);
            for (i, h) in [layout::SEQ_CURRENT_BANC, layout::SEQ_RESERVED_NEXT_BANC].into_iter().enumerate() {
                let mut slot = u64::from(h % 4);
                while fake::read(Self::TEXTS + 0x800 + slot * 8, 4) != [0; 4] {
                    slot = (slot + 1) % 4;
                }
                fake::write_u32(Self::TEXTS + 0x800 + slot * 8, h);
                fake::write_u32(Self::TEXTS + 0x804 + slot * 8, i as u32);
                fake::write_u64(Self::TEXTS + i as u64 * t.stride + t.value, Self::TEXTS + 0x1000 + i as u64 * 0x100);
            }
            fake::map(0x8400_0000, 0x1_0000);
            fake::write_u64(HOLDERS, HOLDERS + 0x100);
            fake::write_u64(HOLDERS + 0x100, MGR);
            fake::write_u64(HOLDERS + 8, HOLDERS + 0x108);
            fake::write_u64(HOLDERS + 0x108, EVENTS);
            crate::locations::fake::set(Location::flags_manager, HOLDERS);
            crate::locations::fake::set(Location::state_eventMgr, HOLDERS + 8);
            fake::write_u64(EVENTS + layout::EVENT_PLAYING.offset(), u64::from(playing));
            let c = FlagKind::Bool.container();
            assert_eq!(c.value, Self::VALUE);
            fake::write_u32(MGR + c.at + 8, 1);
            fake::write_u64(MGR + c.at + 16, ENTRIES);
            fake::write_u64(MGR + c.at + 24, TABLE);
            fake::write_u32(MGR + c.at + 36, 4);
            fake::write_u32(TABLE + u64::from(layout::SEQ_IS_CHILDHOOD % 4) * 8, layout::SEQ_IS_CHILDHOOD);
            fake::write(ENTRIES + Self::VALUE, &[u8::from(child), u8::from(child)]);
            // (the event request's arg: four arguments and a name, in buffers past it)
            fake::add_function(layout::MAKE_ARG.0, |a| {
                let (arg, room) = (a[0], 0x8400_9000);
                fake::write_u32(arg + layout::ARG_CAPACITY.offset(), 4);
                fake::write_u64(arg + layout::ARG_ENTRIES.offset(), room);
                fake::write_u32(arg + layout::ARG_COUNT.offset(), 0);
                for i in 0..4 {
                    let e = room + i * layout::ARG_ENTRY_SIZE;
                    fake::write_u64(e + layout::ENTRY_NAME.offset(), room + 0x1000 + i * 0x40);
                    fake::write_u32(e + layout::ENTRY_NAME_CAP.offset(), 0x40);
                }
                fake::write_u64(arg + layout::ARG_EVENT_NAME.offset(), room + 0x2000);
                fake::write_u32(arg + layout::ARG_EVENT_NAME_CAP.offset(), 0x80);
                host_sys::call::CallResult::default()
            });
            fake::add_function(layout::SET_LINK.0, |_| host_sys::call::CallResult::default());
            fake::add_function(layout::RELEASE_LINK.0, |_| host_sys::call::CallResult::default());
            let requests = std::rc::Rc::new(std::cell::Cell::new(0));
            let answer = std::rc::Rc::new(std::cell::Cell::new(1));
            let queued = std::rc::Rc::new(std::cell::Cell::new(None));
            let queued_first = std::rc::Rc::new(std::cell::Cell::new(false));
            let seen = (requests.clone(), answer.clone(), queued.clone(), queued_first.clone());
            fake::add_function(layout::REQUEST.0, move |_| {
                seen.0.set(seen.0.get() + 1);
                seen.3.set(seen.2.get().is_some());
                host_sys::call::CallResult { x0: seen.1.get(), ..Default::default() }
            });
            if setter {
                let set = std::rc::Rc::clone(&queued);
                fake::add_function(0x8005_0000, move |a| {
                    if a[0] == MGR && a[2] == u64::from(layout::SEQ_IS_CHILDHOOD) {
                        set.set(Some(a[1] & 1 != 0));
                    }
                    host_sys::call::CallResult::default()
                });
                crate::locations::fake::set(Location::flags_setBool, 0x8005_0000);
            }
            fake::set_now(60_000_000_000);
            AgeGame { entry: ENTRIES, answer, queued_first, queued, requests }
        }

        /// The map Link is in, and the one a map change has reserved.
        fn maps(&self, current: &str, reserved: &str) {
            for (i, text) in [current, reserved].into_iter().enumerate() {
                fake::write(Self::TEXTS + 0x1000 + i as u64 * 0x100, &[0; 64]);
                fake::write(Self::TEXTS + 0x1000 + i as u64 * 0x100, text.as_bytes());
            }
        }

        /// The game's update, then the follow-up at its time.
        fn follow(&self, t: &mut Traveller) {
            self.update();
            fake::advance(TELEPORT_CHECK_NS + 1);
            self.frame(t);
        }

        /// One update of Link, and the game's after it.
        fn frame(&self, t: &mut Traveller) {
            let mut raw = guest::Ctx::zeroed();
            raw.x[31] = Self::SP;
            t.followup(&mut GuestCtx::new(&mut raw), 0);
            self.update();
        }

        fn switch(&self, t: &mut Traveller) -> Result<Sent, Refusal> {
            let mut raw = guest::Ctx::zeroed();
            raw.x[31] = Self::SP;
            t.toggle_age(&mut GuestCtx::new(&mut raw), 0)
        }

        /// The game's update of its data: a waiting change is made, in play and in the save's copy, unless the value
        /// in play is that already (the game drops such a change whole).
        fn update(&self) {
            if let Some(v) = self.queued.take()
                && fake::read(self.entry + Self::VALUE, 1) != [u8::from(v)]
            {
                fake::write(self.entry + Self::VALUE, &[u8::from(v), u8::from(v)]);
            }
        }

        /// Link's age (child): in play, and in the save's copy.
        fn child(&self) -> (bool, bool) {
            (fake::read(self.entry + Self::VALUE, 1) == [1], fake::read(self.entry + Self::SAVED, 1) == [1])
        }
    }

    #[test]
    fn the_age_switch_reaches_the_saves_copy() {
        for child in [true, false] {
            let game = AgeGame::new(child, false, true);
            let mut t = Traveller::new();
            let sent = game.switch(&mut t).expect("the map change is sent");
            assert!(sent.accepted);
            assert_eq!(sent.map, if child { "Market_Adult" } else { "Market_Child" }, "the other age's map");
            assert_eq!(game.requests.get(), 1);
            assert!(!game.queued_first.get(), "the map change is asked for before the age is changed");
            assert_eq!(game.child(), (child, child), "nothing is written before the game's update");
            game.update();
            assert_eq!(game.child(), (!child, !child), "the age in play, and the age a save keeps");
        }
    }

    #[test]
    fn a_refused_age_switch_changes_no_age() {
        let game = AgeGame::new(true, true, true);
        assert_eq!(game.switch(&mut Traveller::new()), Err(Refusal::EventPlaying));
        game.update();
        assert_eq!(game.child(), (true, true), "an event plays: neither the age in play nor the save's");
        // (a game build without the setter: refused, as the save would not keep the age)
        let game = AgeGame::new(true, false, false);
        assert_eq!(game.switch(&mut Traveller::new()), Err(Refusal::AgeNotWritten));
        game.update();
        assert_eq!((game.child(), game.requests.get()), ((true, true), 0));
    }

    #[test]
    fn an_age_switch_the_game_drops_never_changes_the_age() {
        // (a map both ages share: Link is at the map asked for whether the game dropped the change or not)
        let game = AgeGame::new(true, false, true);
        game.maps("InsideGanonCastle", "");
        game.answer.set(0);
        let mut t = Traveller::new();
        assert!(!game.switch(&mut t).expect("sent").accepted);
        game.update();
        assert_eq!(game.child(), (true, true), "a save made before the follow-up holds the child");
        game.follow(&mut t);
        assert_eq!((game.child(), game.requests.get()), ((true, true), 1), "dropped: the child, in the save too");

        // (a map of each age: sent once more, dropped once more; looked at between the two as a save would)
        let game = AgeGame::new(true, false, true);
        game.maps("HyruleField_Child", "");
        game.answer.set(0);
        let mut t = Traveller::new();
        assert_eq!(game.switch(&mut t).expect("sent").map, "HyruleField_Adult");
        game.update();
        assert_eq!(game.child(), (true, true), "a save made before the follow-up holds the child");
        game.follow(&mut t);
        assert_eq!((game.child(), game.requests.get()), ((true, true), 2), "sent again: the child still");
        game.follow(&mut t);
        assert_eq!((game.child(), game.requests.get()), ((true, true), 2), "dropped again: the child");
        game.maps("HyruleField_Child", "HyruleField_Adult");
        game.frame(&mut t);
        assert_eq!(game.child(), (true, true), "a later change of map by the game changes no age");

        // (paused past the 8 s guard, and another save loaded: its map and its age are its own)
        let game = AgeGame::new(true, false, true);
        game.maps("HyruleField_Child", "");
        game.answer.set(0);
        let mut t = Traveller::new();
        game.switch(&mut t).expect("sent");
        fake::advance(TELEPORT_GAP_NS);
        game.maps("HyruleField_Adult", "HyruleField_Adult");
        game.follow(&mut t);
        game.follow(&mut t);
        assert_eq!((game.child(), game.requests.get()), ((true, true), 1), "not changed, and not sent again");
    }

    #[test]
    fn an_age_switch_the_game_takes_late_changes_the_age_then() {
        // (answered 0, and its map reserved a moment later: before the follow-up's time)
        let game = AgeGame::new(true, false, true);
        game.maps("InsideGanonCastle", "");
        game.answer.set(0);
        let mut t = Traveller::new();
        game.switch(&mut t).expect("sent");
        game.frame(&mut t);
        assert_eq!(game.child(), (true, true), "not yet");
        game.maps("InsideGanonCastle", "InsideGanonCastle");
        game.frame(&mut t);
        assert_eq!(game.child(), (false, false), "under way: in play and in the save");

        // (one reserved before it was asked for is not its own)
        let game = AgeGame::new(true, false, true);
        game.maps("InsideGanonCastle", "InsideGanonCastle");
        game.answer.set(0);
        let mut t = Traveller::new();
        game.switch(&mut t).expect("sent");
        game.frame(&mut t);
        assert_eq!(game.child(), (true, true), "an older reservation says nothing");

        // (the second request answered)
        let game = AgeGame::new(true, false, true);
        game.maps("HyruleField_Child", "");
        game.answer.set(0);
        let mut t = Traveller::new();
        game.switch(&mut t).expect("sent");
        game.answer.set(1);
        game.follow(&mut t);
        assert_eq!((game.child(), game.requests.get()), ((false, false), 2), "taken the second time");

        // (Link at the other age's map by the follow-up's time)
        let game = AgeGame::new(true, false, true);
        game.maps("HyruleField_Child", "");
        game.answer.set(0);
        let mut t = Traveller::new();
        game.switch(&mut t).expect("sent");
        game.maps("HyruleField_Adult", "");
        game.follow(&mut t);
        assert_eq!((game.child(), game.requests.get()), ((false, false), 1), "arrived");
    }
}
