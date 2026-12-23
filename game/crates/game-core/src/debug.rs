//! The Debug tab's game access: the actions taken at Link's update (teleports, the age switch, the Inventory page's
//! edits, the pouch edits, the hour, Mark and Return), the flight, the free camera and Movement speed (with the mods'
//! speed rates, `player.setSpeedRate`, and Link's gait, `player.state().gait`); and Link's update itself, where they
//! all run.
//!
//! The Debug tab's page, the window and the input devices stay the host's: the menu sets the knobs below, and the
//! host's input reaches here through `host_sys::input`.
//!
//! **Threads.** Link can be updated by a different game worker on successive frames. His update's tools take one
//! lock, tried, not waited for, so two workers never run them at once (a worker that finds it taken skips this
//! update's tools). The flight's hold on his pose and rotation lives in the updating thread's own storage: the two
//! sites that read it (player.pose and player.flightRotation) run inside the same update, on the same thread.

use std::cell::Cell;
use std::collections::VecDeque;
use std::f32::consts::TAU;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, AtomicU64, Ordering};
use std::sync::{Mutex, TryLockError};

use game_sites::SiteCx;
use guest::GuestCtx;
use host_sys::log;

use crate::call::debug as calls;
use crate::flags::{FlagKind, GameData};
use crate::layout::debug as layout;
use crate::layout::travel::SEQ_IS_CHILDHOOD;
use crate::locations::Location;
use crate::lock;
use crate::mem;
use crate::travel::{self, Ask, Outcome, Refusal, Ticket, Traveller};

// ---- the knobs longshot-game sets from the Debug tab (the C's HOS_OPT_CHEAT_*) ----

/// Flight (`HOS_OPT_CHEAT_FLIGHT`). Off by default.
static FLIGHT: AtomicBool = AtomicBool::new(false);
/// The free camera (`HOS_OPT_CHEAT_CAMERA`). Off by default.
static FREE_CAMERA: AtomicBool = AtomicBool::new(false);
/// Movement speed in percent (`HOS_OPT_CHEAT_SPEED`), 100 to 400. 100 (as shipped) by default.
static SPEED_PERCENT: AtomicI32 = AtomicI32::new(100);
/// Heart protection (`HOS_OPT_CHEAT_HEARTS`, or the test runs' switch when the menu has none). Off by default.
static HEART_PROTECTION: AtomicBool = AtomicBool::new(false);
/// The benchmark's heart protection ([`set_benchmark_hearts`]), over the row's. Off by default.
static BENCHMARK_HEARTS: AtomicBool = AtomicBool::new(false);
/// Invincible (the Cheats mod's row): Link takes no hit at all (`crate::invincible`). Off by default.
static INVINCIBLE: AtomicBool = AtomicBool::new(false);
/// Freeze day passage (the Cheats mod's row): the clock takes no step (`frame.wholeTimeOfDay`). Off by default.
static DAY_FROZEN: AtomicBool = AtomicBool::new(false);
/// The Debug tab's action waiting for Link's next update (`HOS_OPT_CHEAT_ACTION`'s take), 0 none.
static MENU_ACTION: AtomicI32 = AtomicI32::new(0);
/// The live input file's `!cheat <action>` waiting (test runs: `game_live_cheat`), 0 none.
static LIVE_ACTION: AtomicI32 = AtomicI32::new(0);

/// The Debug tab's actions waiting their turn after [`MENU_ACTION`] and [`LIVE_ACTION`], one at each of Link's updates
/// ([`queue_action`]).
static QUEUED: Mutex<VecDeque<i32>> = Mutex::new(VecDeque::new());
/// How often the waiting actions were dropped ([`clear_queued_actions`], [`save_read`]): an hour that waits is of one count alone.
static CLEARED: AtomicU32 = AtomicU32::new(0);
/// The most actions waiting in [`QUEUED`].
const QUEUED_MOST: usize = 512;

/// The Debug tools are on: the Cheats mod's row (a run's LONGSHOT_SET too), the mod itself on. Off by default.
static TOOLS_ON: AtomicBool = AtomicBool::new(false);

/// Sets the flight (default off). While an event plays Link is let go whatever this says.
pub fn set_flight(on: bool) {
    FLIGHT.store(on, Ordering::Relaxed);
}

/// Whether the flight is on: an input movie's, while one plays and holds it, else the row's.
#[must_use]
pub fn flight() -> bool {
    movie::get(movie::Knob::Flight).map_or_else(|| FLIGHT.load(Ordering::Relaxed), |v| v > 0)
}

/// Sets the free camera (default off).
pub fn set_free_camera(on: bool) {
    FREE_CAMERA.store(on, Ordering::Relaxed);
}

/// Whether the free camera is on: an input movie's, while one plays and holds it, else the row's.
#[must_use]
pub fn free_camera() -> bool {
    movie::get(movie::Knob::Camera).map_or_else(|| FREE_CAMERA.load(Ordering::Relaxed), |v| v != 0)
}

/// Sets Movement speed in percent (default 100). A value outside 100 to 400 is read as 100.
pub fn set_speed_percent(percent: i32) {
    SPEED_PERCENT.store(percent, Ordering::Relaxed);
}

/// Movement speed in percent as Link's update takes it (100 to 400; anything else 100): an input movie's, while one
/// plays and holds it, else the row's.
#[must_use]
pub fn speed_percent() -> i32 {
    let percent = movie::get(movie::Knob::Speed).unwrap_or_else(|| SPEED_PERCENT.load(Ordering::Relaxed));
    if (100..=400).contains(&percent) { percent } else { 100 }
}

/// The slowest a mod's speed rate (`player.setSpeedRate`), and Link's speed with it, may be: a quarter of his own.
pub const SPEED_RATE_MIN: f32 = 0.25;
/// The fastest a mod's speed rate, and Link's speed with Movement speed and it together, may be: 4 times his own, as
/// Movement speed's own top (400%).
pub const SPEED_RATE_MAX: f32 = 4.0;

/// Link's gait, as the speed sites class the speed the game sets on his character controller ([`gait_of`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Gait {
    /// Slower than [`GAIT_RUN_FROM`] of his run.
    Walk,
    /// From [`GAIT_RUN_FROM`] of his run to [`GAIT_SPRINT_FROM`].
    Run,
    /// From [`GAIT_SPRINT_FROM`] of his run.
    Sprint,
}

impl Gait {
    /// Every gait, in the order of [`set_mod_speed_rates`]' rates.
    pub const ALL: [Self; 3] = [Self::Walk, Self::Run, Self::Sprint];

    /// Its name in the API (`player.state().gait`).
    #[must_use]
    pub const fn name(self) -> &'static str {
        match self {
            Self::Walk => "walk",
            Self::Run => "run",
            Self::Sprint => "sprint",
        }
    }

    /// Its index in [`Self::ALL`].
    #[must_use]
    pub const fn index(self) -> usize {
        self as usize
    }
}

/// The mods' speed rates (`player.setSpeedRate`), as f32 bits, each 1 (none) by default: on every path (all gaits),
/// then while he walks, runs and sprints. Each is the product of the rates the mods hold for it.
static MOD_SPEED_RATES: [AtomicU32; 4] = [const { AtomicU32::new(1.0_f32.to_bits()) }; 4];

/// The least the mods' rates together need be: below it Link's speed is the least anyway, Movement speed being at most
/// [`SPEED_RATE_MAX`] (the mods' product is kept from this to [`SPEED_RATE_MAX`], [`mod_rate_of_logs`]).
pub const MOD_RATES_MIN: f32 = SPEED_RATE_MIN / SPEED_RATE_MAX;

/// The mods' rates together from the sum of their natural logarithms (each rate's `ln`): the product, kept from
/// [`MOD_RATES_MIN`] to [`SPEED_RATE_MAX`], past which Movement speed (1 to 4 times) cannot bring Link's speed back
/// inside the bounds. A sum never overflows as a product of many rates would (64 holds of 4x is 4^64), and rates that
/// cancel (4x on every path, 0.25x for a gait) cancel exactly before the bounds.
#[must_use]
pub fn mod_rate_of_logs(sum: f64) -> f32 {
    let (lo, hi) = (f64::from(MOD_RATES_MIN).ln(), f64::from(SPEED_RATE_MAX).ln());
    if sum.is_nan() {
        return 1.0;
    }
    #[allow(clippy::cast_possible_truncation, reason = "from 1/16 to 4")]
    let rate = sum.clamp(lo, hi).exp() as f32;
    rate.clamp(MOD_RATES_MIN, SPEED_RATE_MAX)
}

/// Holds the mods' speed rates (`player.setSpeedRate`), multiplied into Movement speed's at Link's next update: `all`
/// on every path (when his gait is not classed), and `gaits` while his gait is that one (walk, run, sprint,
/// [`Gait::ALL`]'s order), each the whole of the mods' rates then: those on every path times those for the gait. The
/// API makes them from the rates each mod holds ([`mod_rate_of_logs`]); one that is not a finite number above 0 is 1
/// (none). The product with Movement speed is kept within the bounds at the update.
pub fn set_mod_speed_rates(all: f32, gaits: [f32; 3]) {
    let ok = |r: f32| if r.is_finite() && r > 0.0 { r } else { 1.0 };
    MOD_SPEED_RATES[0].store(ok(all).to_bits(), Ordering::Relaxed);
    for (slot, r) in MOD_SPEED_RATES[1..].iter().zip(gaits) {
        slot.store(ok(r).to_bits(), Ordering::Relaxed);
    }
}

/// The mods' speed rates held: on every path, and by gait ([`set_mod_speed_rates`]; 1: none).
#[must_use]
pub fn mod_speed_rates() -> (f32, [f32; 3]) {
    let at = |i: usize| f32::from_bits(MOD_SPEED_RATES[i].load(Ordering::Relaxed));
    (at(0), [at(1), at(2), at(3)])
}

/// Link's speed rate from Movement speed's `percent` and the mods' `rate`: their product, from [`SPEED_RATE_MIN`] to
/// [`SPEED_RATE_MAX`] (Movement speed alone, 100 to 400%, is never changed by the bounds).
#[must_use]
#[allow(clippy::float_cmp, reason = "1 exactly is no mod's rate, as set_mod_speed_rates stores it")]
pub fn combined_speed_rate(percent: i32, rate: f32) -> f32 {
    // (the default, Movement speed at 100% and no mod's rate: his own speed, nothing worked out)
    if percent == 100 && rate == 1.0 {
        return 1.0;
    }
    #[allow(clippy::cast_precision_loss, reason = "a percent from 100 to 400")]
    let cheat = percent as f32 / 100.0;
    (cheat * rate).clamp(SPEED_RATE_MIN, SPEED_RATE_MAX)
}

/// Link's speed rates from Movement speed's `percent` and the mods' rates (`all`, and by gait, as
/// [`set_mod_speed_rates`] takes them): with no gait (not classed, or this build's speeds not known) first, then while
/// he walks, runs and sprints, each within the bounds.
#[must_use]
pub fn speed_rates(percent: i32, all: f32, gaits: [f32; 3]) -> [f32; 4] {
    [
        combined_speed_rate(percent, all),
        combined_speed_rate(percent, gaits[0]),
        combined_speed_rate(percent, gaits[1]),
        combined_speed_rate(percent, gaits[2]),
    ]
}

/// Link's speed rate as his update takes it while his gait is `gait`: Movement speed's (an input movie's while one
/// holds it) times the mods' then.
#[must_use]
pub fn speed_rate_for(gait: Option<Gait>) -> f32 {
    let (all, gaits) = mod_speed_rates();
    speed_rates(speed_percent(), all, gaits)[gait.map_or(0, |g| g.index() + 1)]
}

/// Link's speed rate as his update takes it with his gait now ([`gait_now`]).
#[must_use]
pub fn speed_rate() -> f32 {
    speed_rate_for(gait_now())
}

/// Sets heart protection (default off): Link takes no damage (read by the damage's site, `hos_game_hearts_enabled`).
pub fn set_heart_protection(on: bool) {
    HEART_PROTECTION.store(on, Ordering::Relaxed);
}

/// Sets the benchmark's own heart protection (`api::benchmark`, for a whole benchmark run): Link takes no damage
/// whatever the Cheats row says, so nothing ends a run early. Off by default.
pub fn set_benchmark_hearts(on: bool) {
    BENCHMARK_HEARTS.store(on, Ordering::Relaxed);
}

/// Whether heart protection is on (`hos_game_hearts_enabled`): the benchmark's, else an input movie's while one plays
/// and holds it, else the row's.
#[must_use]
pub fn hearts_protected() -> bool {
    if BENCHMARK_HEARTS.load(Ordering::Relaxed) {
        return true;
    }
    match movie::get(movie::Knob::Hearts) {
        Some(v) if v >= 0 => v != 0,
        _ => HEART_PROTECTION.load(Ordering::Relaxed), // (-1: the recording left it untouched)
    }
}

/// Sets Invincible (default off): the game turns every hit on Link away, with no damage and no reaction
/// (`crate::invincible`, at his update).
pub fn set_invincible(on: bool) {
    INVINCIBLE.store(on, Ordering::Relaxed);
}

/// Whether Invincible is on.
#[must_use]
pub fn invincible() -> bool {
    INVINCIBLE.load(Ordering::Relaxed)
}

/// Sets Freeze day passage (default off): the time of day stays where it is, but for a time set (Time of day's, the
/// game's own).
pub fn set_day_frozen(on: bool) {
    DAY_FROZEN.store(on, Ordering::Relaxed);
}

/// Whether Freeze day passage is on.
#[must_use]
pub fn day_frozen() -> bool {
    DAY_FROZEN.load(Ordering::Relaxed)
}

/// Sets whether the Debug tools are on (the Cheats mod, as its rows say; off when it stops). Off: the actions waiting
/// are dropped.
pub fn set_tools_on(on: bool) {
    TOOLS_ON.store(on, Ordering::Relaxed);
    if !on {
        clear_queued_actions();
    }
}

/// Whether the Debug tools are on, which the rows under them (Damage taken's too) need.
#[must_use]
pub fn tools_on() -> bool {
    TOOLS_ON.load(Ordering::Relaxed)
}

/// An input movie's Debug knobs: a recording holds the values the knobs had (the old renderer's answers to the
/// `HOS_OPT_*` numbers 32, 33, 35 and 36: heart protection, flight, the free camera and Link's speed in percent; Damage
/// taken's 55 went with its native mod, and a movie's recording of it is no knob), and its replay gives them to the game over the rows, for the rest of the run, without
/// touching the player's settings or asking whether the replaying run has the Debug tools on (host/input_movie.c;
/// `longshot-game`'s `game_movie_setting` decodes the numbers).
pub mod movie {
    use std::sync::atomic::{AtomicI32, AtomicU32, Ordering};

    /// A knob a movie may hold.
    #[derive(Debug, Clone, Copy, PartialEq, Eq)]
    pub enum Knob {
        /// Heart protection: non-zero on; -1 the run's own (untouched when it was recorded).
        Hearts,
        /// Flight: above 0 on.
        Flight,
        /// The free camera: non-zero on.
        Camera,
        /// Link's speed in percent.
        Speed,
    }

    const KNOBS: usize = 4;
    static HELD: AtomicU32 = AtomicU32::new(0);
    static VALUES: [AtomicI32; KNOBS] = [const { AtomicI32::new(0) }; KNOBS];

    /// The movie's value of `knob`, `None` when it holds none.
    #[must_use]
    pub fn get(knob: Knob) -> Option<i32> {
        let k = knob as usize;
        (HELD.load(Ordering::Acquire) >> k & 1 != 0).then(|| VALUES[k].load(Ordering::Relaxed))
    }

    /// The movie holds `knob` at `value`; `None`: it no longer does (the row's again).
    pub fn set(knob: Knob, value: Option<i32>) {
        let k = knob as usize;
        match value {
            Some(v) => {
                VALUES[k].store(v, Ordering::Relaxed);
                HELD.fetch_or(1 << k, Ordering::Release);
            }
            None => {
                HELD.fetch_and(!(1 << k), Ordering::Release);
            }
        }
    }

    /// Every knob the row's again.
    pub fn clear() {
        HELD.store(0, Ordering::Release);
    }
}

/// The Debug tab's action, taken at Link's next update (an [`Action`]'s [`Action::code`]); one waiting is replaced.
pub fn give_action(code: i32) {
    MENU_ACTION.store(code, Ordering::Relaxed);
}

/// An action after those queued before it, each taken at an update of Link's of its own: none replaces another (an
/// inventory edit that takes several). Dropped past [`QUEUED_MOST`] waiting.
pub fn queue_action(code: i32) {
    let mut q = lock(&QUEUED);
    if q.len() < QUEUED_MOST {
        q.push_back(code);
    }
}

/// The queued actions not taken yet.
#[must_use]
pub fn queued_actions() -> usize {
    lock(&QUEUED).len()
}

/// The queued actions dropped (no save to edit, or the Debug tools gone off), an hour that waits for its lock, and the
/// Progress pages' edits waiting with them ([`crate::edits`]): what those already made left is still put right (a save or
/// a map loading drops it).
pub fn clear_queued_actions() {
    drop_waiting_actions();
    crate::edits::drop_waiting("no save to edit, or the Debug tools went off");
}

/// Another save is read (the player's load or a mod's, from the title or the pause menu: the host's file system says so,
/// longshot-game's `game_save_note`): the queued actions and an hour that waits for its lock are dropped, as they were
/// asked of the save before. The Progress pages drop their own edits at a load, and say why.
pub fn save_read() {
    drop_waiting_actions();
}

fn drop_waiting_actions() {
    CLEARED.fetch_add(1, Ordering::Release);
    lock(&QUEUED).clear();
}

/// The live input file's action (test runs), taken at Link's next update after the Debug tab's.
pub fn give_live_action(code: i32) {
    LIVE_ACTION.store(code, Ordering::Relaxed);
}

/// Whether the flight's double-jump shortcut may work: Link is in play, no event (a cutscene, a map change) plays and
/// none of the game's menus is up (its pause menu, a panel's page: two presses of Back there, B with the game's Swap
/// Jump Controls on, are the menu's) (`hos_game_flight_shortcut_ready`).
#[must_use]
pub fn flight_shortcut_ready() -> bool {
    crate::session::player_seen() && !travel::event_playing() && !crate::menus::up_now()
}

// ---- the actions ----

/// The age switch's action code (the Debug tab's Age row).
pub const AGE_ACTION: i32 = 999;
/// The first teleport's action code: destination `i` is this plus `i`.
pub const TELEPORT_ACTION: i32 = 1000;
/// The Inventory page's first action code: item `i`'s operation `op` is this plus `i * 256 + op`.
pub const INVENTORY_ACTION: i32 = 3000;
/// The pouch edits' first action code: pouch content `i` changed by `d` (-10 to 10) is this plus `i * 32 + d + 10`.
pub const POUCH_ACTION: i32 = 200;
/// The hour's first action code: hour `h` is this plus `h`.
pub const HOUR_ACTION: i32 = 100;
/// The Inventory page's operation that unlocks (adds one) or relocks (removes all), by what Link holds when the game
/// takes it.
pub const INVENTORY_TOGGLE: u32 = 200;
/// The Inventory page's operation that unlocks (adds one) unless Link holds it when the game takes it: the menu's, so
/// that an edit worked out before an earlier one was made (a Bow, which comes with its Quiver, then the Quiver) asks for
/// what the player asked, not the opposite of what Link then holds (#2980).
pub const INVENTORY_UNLOCK: u32 = 201;
/// The Inventory page's operation that relocks (removes all) if Link holds it when the game takes it.
pub const INVENTORY_RELOCK: u32 = 202;

/// One of the Debug tab's actions, as the menu, the live input file, the control bridge and the input movie name it
/// (an action code, recorded by the input movie as it is).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Action {
    /// Mark Link's position.
    Mark,
    /// Return Link to the mark.
    Return,
    /// Set the world clock to the hour (0 to 23).
    SetHour(u32),
    /// A pouch edit, by its code (200 to 998; checked when made).
    PouchEdit(i32),
    /// The age switch.
    AgeSwitch,
    /// A teleport to the destination of that number.
    Teleport(usize),
    /// An Inventory page edit: the item's place in [`travel::INVENTORY_ITEMS`], and the operation (0 to 127 adds
    /// `op - 64`; [`INVENTORY_TOGGLE`] unlocks or relocks; [`INVENTORY_UNLOCK`] and [`INVENTORY_RELOCK`] do the one).
    Inventory {
        /// The item.
        item: usize,
        /// The operation.
        op: u32,
    },
}

impl Action {
    /// The action of a code, `None` for 0 and codes that name none (the C's order of tests).
    #[must_use]
    pub fn from_code(code: i32) -> Option<Self> {
        let items = travel::INVENTORY_ITEMS.len() as i32;
        if (INVENTORY_ACTION..INVENTORY_ACTION + 256 * items).contains(&code) {
            let k = (code - INVENTORY_ACTION) as u32;
            Some(Action::Inventory { item: (k / 256) as usize, op: k % 256 })
        } else if code == AGE_ACTION {
            Some(Action::AgeSwitch)
        } else if code >= TELEPORT_ACTION {
            Some(Action::Teleport((code - TELEPORT_ACTION) as usize))
        } else if code >= POUCH_ACTION {
            Some(Action::PouchEdit(code))
        } else if (HOUR_ACTION..HOUR_ACTION + 24).contains(&code) {
            Some(Action::SetHour((code - HOUR_ACTION) as u32))
        } else if code == 2 {
            Some(Action::Mark)
        } else if code == 3 {
            Some(Action::Return)
        } else {
            None
        }
    }

    /// Its code.
    #[must_use]
    pub fn code(self) -> i32 {
        match self {
            Action::Mark => 2,
            Action::Return => 3,
            Action::SetHour(h) => HOUR_ACTION + h as i32,
            Action::PouchEdit(code) => code,
            Action::AgeSwitch => AGE_ACTION,
            Action::Teleport(i) => TELEPORT_ACTION + i as i32,
            Action::Inventory { item, op } => INVENTORY_ACTION + item as i32 * 256 + op as i32,
        }
    }
}

// ---- Link's update ----

/// The flight's and Mark's state, kept between Link's updates.
#[derive(Debug)]
struct Flight {
    flying_actor: u64,
    marked_actor: u64,
    marked_controller: u64,
    last_tick: i64,
    last_player_tick: i64,
    /// Where the flight holds Link.
    target: [f32; 3],
    velocity: [f32; 3],
    mark: [f32; 3],
    yaw: f32,
}

/// An hour asked for while the story holds the clock: the locks are let go, and it is set once they read so.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct HourAsk {
    hour: u32,
    /// [`CLEARED`] when it was asked for: it is dropped with the other waiting actions. A slow frame or a map change keeps
    /// it: the save is the same, and its flags are let go already.
    cleared: u32,
    /// The locks let go.
    locks: [Option<ClockLock>; 2],
    /// Link's updates since the locks were let go.
    waited: u32,
}

/// The most of Link's updates an hour waits for the locks to let go (the game makes a queued flag at its next update).
const HOUR_WAIT: u32 = 120;

/// What Link's update's tools keep: travel's, the flight's, the hour waiting, and the last Movement speed and gait
/// logged.
#[derive(Debug)]
struct Tools {
    travel: Traveller,
    flight: Flight,
    hour: Option<HourAsk>,
    speed_logged: i32,
    gait_logged: Option<Gait>,
    gait_logged_ns: i64,
}

impl Tools {
    const fn new() -> Self {
        Self {
            travel: Traveller::new(),
            flight: Flight {
                flying_actor: 0,
                marked_actor: 0,
                marked_controller: 0,
                last_tick: 0,
                last_player_tick: 0,
                target: [0.0; 3],
                velocity: [0.0; 3],
                mark: [0.0; 3],
                yaw: 0.0,
            },
            hour: None,
            speed_logged: 100,
            gait_logged: None,
            gait_logged_ns: 0,
        }
    }
}

static TOOLS: Mutex<Tools> = Mutex::new(Tools::new());
/// Whether HOS_INPUT_SYNC's "not put back" was said (once a run).
static SYNC_SAID: AtomicBool = AtomicBool::new(false);

/// What the flight hands to the two sites inside the same update of Link's (this thread's): the controller whose
/// rotation it sets while it moves him, the actor whose pose it turns once, and his yaw.
#[derive(Debug, Clone, Copy)]
struct FlightHold {
    controller: u64,
    pose_actor: u64,
    yaw: f32,
}

thread_local! {
    static HOLD: Cell<FlightHold> = const { Cell::new(FlightHold { controller: 0, pose_actor: 0, yaw: 0.0 }) };
}

fn hold() -> FlightHold {
    HOLD.with(Cell::get)
}

fn set_hold(f: impl FnOnce(&mut FlightHold)) {
    HOLD.with(|h| {
        let mut v = h.get();
        f(&mut v);
        h.set(v);
    });
}

/// Link's update (player.update, `hos_game_lift_player`): `actor` is the one the movement update runs for. Only Link's
/// (GameActor's vtable, his movement pointing back at him, his player record) goes on: the services are told he was
/// seen, the opening skip lets go when no event plays, the high-fps fix and the actor spawner have their turn, then
/// the Debug tab's tools, the control bridge's state tap and the input movie.
pub fn player_update(g: &mut GuestCtx<'_>, actor: u64) {
    set_hold(|h| h.pose_actor = 0);
    let vtable = Location::actors_vtable.addr();
    if vtable == 0 || mem::read::<u64>(actor, 0) != Some(vtable) {
        return;
    }
    let components = layout::ACTOR_COMPONENTS.read(actor).unwrap_or(0);
    let movement = if components != 0 { layout::COMPONENTS_MOVEMENT.read(components).unwrap_or(0) } else { 0 };
    if movement < layout::HEAP_BASE + layout::MOVEMENT_IN_PLAYER
        || layout::MOVEMENT_ACTOR.read(movement) != Some(actor)
        || !crate::session::is_player(movement - layout::MOVEMENT_IN_PLAYER)
    {
        return;
    }
    crate::player::seen(actor);
    crate::session::note_player_seen();
    if !travel::event_playing() {
        // the opening has let Link go: later events keep their own skip (a mod's too)
        let _ = crate::skips::site(g, crate::skips::SiteMode::Released);
    }
    crate::fixes::high_fps::note_link(components);
    crate::spawn::link_update(g);
    crate::invincible::link_update(g, components);
    crate::player::lock_on_link_update(g, actor, components);

    let mut tools = match TOOLS.try_lock() {
        Ok(t) => t,
        Err(TryLockError::Poisoned(p)) => p.into_inner(),
        Err(TryLockError::WouldBlock) => return,
    };
    tools.update(g, actor, components);
    crate::state_tap::tap(actor);
    // an input recording's marks and anchors, and a replay held to them: Link's position after each update; nothing
    // read with nothing recorded or played
    if host_sys::movie::active() {
        let pos = read_vec3_f32(actor, layout::ACTOR_POS).unwrap_or([0.0; 3]);
        let face = link_facing(actor);
        if let Some(put) = host_sys::movie::link(pos, face, crate::player::vel(actor))
            && !match put.vel {
                Some(vel) => pin_link(g, actor, put.to, vel, put.face),
                None => put_link(g, actor, components, put.to, put.face),
            }
            && !SYNC_SAID.swap(true, Ordering::Relaxed)
        {
            log::info("input: HOS_INPUT_SYNC: Link's character controller was not found: he is not put back");
        }
    }
}

impl Tools {
    /// The Debug tab's tools at Link's update (`game_update_player_cheats`).
    fn update(&mut self, g: &mut GuestCtx<'_>, actor: u64, components: u64) {
        self.travel.perf_pose(actor);
        crate::travel::Traveller::turf_actor(actor);
        // An event that takes Link (a map change he flew into, the age switch's, a cutscene) waits for him to stand,
        // and the flight holds him in the air: the screen the event had faded stayed black until the flight was
        // switched off. While an event plays he is let go and lands; the flight takes him again, from where he then
        // stands, when it has ended.
        let flying = flight() && !travel::event_playing();
        let f = &mut self.flight;
        if !flying {
            f.flying_actor = 0;
        }
        let now = host_sys::time::now_ns();
        if f.marked_actor != actor || now - f.last_player_tick > 2_000_000_000 {
            f.marked_controller = 0;
        }
        if self.hour.is_some_and(|h| h.cleared != CLEARED.load(Ordering::Acquire)) {
            self.hour = None;
        }
        f.last_player_tick = now;

        let mut code = MENU_ACTION.swap(0, Ordering::Relaxed);
        if code == 0 {
            code = LIVE_ACTION.swap(0, Ordering::Relaxed);
        }
        if code == 0 {
            code = lock(&QUEUED).pop_front().unwrap_or(0);
        }
        // (the control bridge's, the API's or the input movie's teleport or age switch: what came of it is kept for
        // its asker)
        let mut bridge: Option<Ticket> = None;
        let mut bridge_adult: Option<bool> = None;
        if code == 0
            && let Some((ticket, ask)) = travel::take()
        {
            bridge = Some(ticket);
            match ask {
                Ask::Age { adult } => {
                    code = AGE_ACTION;
                    bridge_adult = Some(adult);
                }
                Ask::Teleport(i) => code = Action::Teleport(i).code(),
            }
        }
        // (issue 1113) an input recording's playback gives the recording's actions at their frame and takes none of
        // the player's (the menu's, the live file's, the bridge's, which is told so)
        let live = code;
        let (given, dropped) = host_sys::movie::action(live);
        code = given;
        if dropped && let Some(t) = bridge.take() {
            travel::finish(t, Outcome::Refused(Refusal::RecordingPlays));
        }
        if code != live {
            bridge_adult = None; // (the recording's age switch: a switch, as it was taken)
        }
        // (what the game took, for an input recording: not an age switch to the age Link has)
        let mut taken = code;
        self.travel.followup(g, actor);
        self.travel.refresh_inventory(g, now);
        self.player_speed(components);
        self.travel.refresh_map(g, now);
        let action = Action::from_code(code);
        match action {
            Some(Action::Inventory { item, op }) => {
                inventory_edit(g, item, op);
            }
            Some(Action::AgeSwitch) => {
                // (the asker's: Link's age now, not its sample's; already the age wanted, nothing to flip)
                let child = GameData::current().and_then(|m| m.bool(SEQ_IS_CHILDHOOD));
                if let (Some(adult), Some(child)) = (bridge_adult, child)
                    && adult != child
                {
                    let age = if child { "child" } else { "adult" };
                    log::info(&format!("cheats: age toggle: Link is the {age} already"));
                    if let Some(t) = bridge {
                        travel::finish(t, Outcome::AlreadyThatAge);
                    }
                    taken = 0;
                } else {
                    let r = self.travel.toggle_age(g, actor);
                    if let Some(t) = bridge {
                        travel::finish(t, Outcome::of(r));
                    }
                }
            }
            Some(Action::Teleport(i)) => {
                let r = self.travel.teleport(g, actor, i);
                if let Some(t) = bridge {
                    travel::finish(t, Outcome::of(r));
                }
            }
            Some(Action::PouchEdit(code)) => edit_pouch(g, code),
            Some(Action::SetHour(h)) => self.ask_hour(g, h),
            Some(Action::Mark | Action::Return) | None => {}
        }
        if !matches!(action, Some(Action::SetHour(_))) {
            self.hour_step(g);
        }
        // (the Progress pages' next edit: its flags and gifts together, on the inventory as it is now. Not at an update
        // that took an action: the game takes a change at its next update, so the edit would start from the counts
        // before the Inventory's change, and one bottle or bag would be taken or given twice)
        if action.is_none() {
            crate::edits::apply_next(g);
        }
        host_sys::movie::action_taken(taken); // (recording: the action at its frame)
        let marking = action == Some(Action::Mark);
        let returning_asked = action == Some(Action::Return);
        if flying || marking || returning_asked {
            self.fly(g, actor, components, flying, marking, returning_asked, now);
        }
    }

    /// Sets the clock to `hour`:00: at once, or, while the story's locks hold it ([`clock_locks`]), once they are let go.
    /// The locks' flags are the save's: they are left alone when the clock could not be set after.
    fn ask_hour(&mut self, g: &mut GuestCtx<'_>, hour: u32) {
        self.hour = None;
        if world_with_clock().is_none() {
            return set_time(g, hour); // (it says so)
        }
        let mgr = GameData::current();
        let step = mgr.and_then(|m| m.number(FlagKind::Enum, layout::DEKU_TREE_STEP));
        let locks = clock_locks(step, |flag| mgr.and_then(|m| m.bool(flag)));
        let Some(mgr) = mgr.filter(|_| locks.iter().any(Option::is_some)) else { return set_time(g, hour) };
        for lock in locks.iter().flatten() {
            if let Err(e) = mgr.set_bool_queued(g, lock.flag, lock.free) {
                log::info(&format!("cheats: the story holds the clock ({}), not let go: {e}", lock.name));
                return;
            }
            log::info(&format!("cheats: the story held the clock: {} set to {}", lock.name, lock.free));
        }
        self.hour = Some(HourAsk { hour, cleared: CLEARED.load(Ordering::Acquire), locks, waited: 0 });
    }

    /// The hour waiting ([`Tools::ask_hour`]) set once each lock let go reads so (a flag not read is not let go): the
    /// clock's update drops a time asked for while one holds, and the flags change at the game's next update, not at once.
    fn hour_step(&mut self, g: &mut GuestCtx<'_>) {
        let Some(ask) = self.hour.as_mut() else { return };
        ask.waited += 1;
        let (hour, late) = (ask.hour, ask.waited >= HOUR_WAIT);
        let mgr = GameData::current();
        if ask.locks.iter().flatten().all(|l| mgr.and_then(|m| m.bool(l.flag)) == Some(l.free)) {
            self.hour = None;
            set_time(g, hour);
        } else if late {
            self.hour = None;
            log::info(&format!("cheats: the story still holds the clock: {hour:02}:00 not set"));
        }
    }

    /// Movement speed, the mods' speed rates and his gait (`game_player_speed`): Link's controller, the rates and his
    /// run for [`cct_speed`], which classes his gait and scales the forward speed the game sets on the controller.
    /// (The controller's speed rate beside it, +476, is no use: the game sets it again before each step.)
    /// (The mods' rates are not logged here: a mod may change its own every frame; the API logs its hold and release.)
    #[allow(clippy::float_cmp, reason = "1 exactly is his own speed")]
    fn player_speed(&mut self, components: u64) {
        let percent = speed_percent();
        let (all, gaits) = mod_speed_rates();
        let rates = speed_rates(percent, all, gaits);
        let run = run_for_gait(gait_wanted(), own_speeds);
        let controller =
            if run > 0.0 || rates.iter().any(|&r| r != 1.0) { player_controller(components).unwrap_or(0) } else { 0 };
        SPEED_CONTROLLER.store(controller, Ordering::Relaxed);
        for (slot, r) in SPEED_NOW.iter().zip(rates) {
            slot.store(r.to_bits(), Ordering::Relaxed);
        }
        RUN_NOW.store(run.to_bits(), Ordering::Relaxed);
        // (the gait his last update classed, told when it changes, at most 4 times a second (a stick held at a
        //  threshold can flip it each update): the thresholds as the game's speeds meet them)
        if run > 0.0 {
            let gait = gait_now();
            let now = host_sys::time::now_ns();
            if gait != self.gait_logged && now - self.gait_logged_ns >= 250_000_000 {
                let speed = f32::from_bits(GAIT_SPEED.load(Ordering::Relaxed));
                let name = gait.map_or("none", Gait::name);
                let share = speed / run;
                log::debug(&format!("player: gait {name} at {speed:.2} m/s, {share:.3} of his run ({run} m/s)"));
                self.gait_logged = gait;
                self.gait_logged_ns = now;
            }
        }
        LINK_UPDATES.fetch_add(1, Ordering::Relaxed);
        if percent != self.speed_logged {
            log::info(&format!("cheats: movement speed {percent}%"));
        }
        self.speed_logged = percent;
    }

    /// Mark, Return and the flight: Link moved through the game's own move of his character controller.
    #[allow(clippy::too_many_arguments, reason = "the update's state, handed down as the C's locals")]
    #[allow(clippy::fn_params_excessive_bools, reason = "the update's three switches, as the C's locals")]
    fn fly(
        &mut self,
        g: &mut GuestCtx<'_>,
        actor: u64,
        components: u64,
        flying: bool,
        marking: bool,
        returning_asked: bool,
        now: i64,
    ) {
        // Follow OneShotPhysicsCctChangePosition to Link's controller.
        let Some(controller) = player_controller(components) else { return };
        if !controller_moves() {
            return;
        }
        let f = &mut self.flight;
        if marking {
            f.mark = read_vec3_f32(actor, layout::ACTOR_POS).unwrap_or([0.0; 3]);
            f.marked_actor = actor;
            f.marked_controller = controller;
            log::info(&format!("cheats: marked position {:.2} {:.2} {:.2}", f.mark[0], f.mark[1], f.mark[2]));
        }
        let returning = returning_asked && f.marked_controller == controller;
        if returning_asked && !returning {
            log::info("cheats: no mark for this player controller");
        }
        if !flying && !returning {
            return;
        }
        let elapsed = now - f.last_tick;
        if f.flying_actor != actor {
            let x = layout::ACTOR_FACING_X.read(actor).unwrap_or(0.0);
            let z = layout::ACTOR_FACING_Z.read(actor).unwrap_or(0.0);
            f.yaw = x.atan2(z);
        }
        if returning {
            f.target = f.mark;
            f.velocity = [0.0; 3];
            f.flying_actor = if flying { actor } else { 0 };
        } else if f.flying_actor != actor
            || !(0..=250_000_000).contains(&elapsed)
            || moved_away(read_vec3_f32(actor, layout::ACTOR_POS).unwrap_or([0.0; 3]), f.target)
        {
            // (a new flight, a pause, or the game moved him: held from where he is)
            f.target = read_vec3_f32(actor, layout::ACTOR_POS).unwrap_or([0.0; 3]);
            f.velocity = [0.0; 3];
            f.flying_actor = actor;
            f.last_tick = now;
            return;
        } else if elapsed == 0 {
            return;
        }
        f.last_tick = now;

        if !returning {
            let dt = (elapsed as f32 * 1e-9).min(0.05);
            let desired = if host_sys::input::pads_taken() || free_camera() {
                [0.0; 3]
            } else {
                steer(host_sys::input::flight_axes(), key_axis("PageUp", "PageDown"), camera_right())
            };
            step_flight(f, desired, dt);
        }

        // (the position below the stack, x1 pointing at it, the call's stack)
        let arg = g.sp().wrapping_sub(layout::PUT_GAP);
        if !write_position(arg, f.target) {
            return;
        }
        let held = flying && !returning;
        let yaw = f.yaw;
        set_hold(|h| {
            h.yaw = yaw;
            h.pose_actor = if held { actor } else { 0 };
            h.controller = if held { controller } else { 0 };
        });
        let lr = g.lr(); // (LR as the update had it)
        let _ = calls::cct_change_position(g, controller, arg, lr);
        set_hold(|h| h.controller = 0);
        if returning {
            log::info(&format!("cheats: returned to {:.2} {:.2} {:.2}", f.mark[0], f.mark[1], f.mark[2]));
        }
    }
}

/// The flight's desired direction from the flight's input (`hos_flight_input`: the left stick's x and y as two
/// signed 16-bit words, then the climb, -1 to 1, as a third), the Page Up / Page Down keys (`vertical`, which win over
/// the climb) and the camera's right on the ground (`(x, z)`, unit): right and forward along the camera.
#[must_use]
pub fn steer(axes: u64, vertical: i32, (rx, rz): (f32, f32)) -> [f32; 3] {
    let right = f32::from(axes as i16) / 32767.0;
    let forward = f32::from((axes >> 16) as i16) / 32767.0;
    let up = if vertical != 0 { vertical as f32 } else { f32::from((axes >> 32) as i16) };
    [rx * right + rz * forward, up, rz * right - rx * forward]
}

/// One step of the flight towards `desired`: 4 units a second at most, eased (the velocity's blend), and Link turned
/// towards where he goes at 8 radians a second at most.
fn step_flight(f: &mut Flight, desired: [f32; 3], dt: f32) {
    let length = (desired[0] * desired[0] + desired[1] * desired[1] + desired[2] * desired[2]).sqrt();
    let speed = 4.0 / length.max(1.0);
    let blend = 1.0 - (-12.0 * dt).exp();
    for ((v, t), d) in f.velocity.iter_mut().zip(&mut f.target).zip(desired) {
        *v += (d * speed - *v) * blend;
        *t += *v * dt;
    }
    if desired[0].hypot(desired[2]) > 0.08 {
        let delta = remainder(desired[0].atan2(desired[2]) - f.yaw, TAU);
        f.yaw += (8.0 * dt).min(delta).max(-8.0 * dt);
    }
}

/// `remainderf`: `a` less the nearest whole number of `b`s (ties to even), in `[-b/2, b/2]`.
#[must_use]
pub fn remainder(a: f32, b: f32) -> f32 {
    let (a, b) = (f64::from(a), f64::from(b));
    (a - (a / b).round_ties_even() * b) as f32
}

/// Whether the game moved Link since the flight last placed him (`game_flight_moved_away`): more than 2 units (the
/// flight moves him 4 a second) from where it holds him. A respawn after a fall or a warp keeps his actor, so the
/// flight took him straight back over the same drop: he fell, respawned and fell again until the flight was switched
/// off. It starts again from where the game put him instead.
#[must_use]
pub fn moved_away(pos: [f32; 3], held: [f32; 3]) -> bool {
    let apart: f32 = (0..3).map(|i| (pos[i] - held[i]) * (pos[i] - held[i])).sum();
    apart > 2.0 * 2.0
}

/// A key pair as an axis: `up` down is 1, `down` down is -1, both or neither 0.
fn key_axis(up: &str, down: &str) -> i32 {
    let key = |n| i32::from(host_sys::input::key_down(n).unwrap_or(false));
    key(up) - key(down)
}

/// The gameplay camera's right on the ground, unit; `(1, 0)` with no gameplay view.
fn camera_right() -> (f32, f32) {
    gameplay_view()
        .filter(|&v| is_gameplay_view(v))
        .and_then(|v| Some((layout::VIEW_RIGHT_X.read(v)?, layout::VIEW_RIGHT_Z.read(v)?)))
        .and_then(|(x, z)| {
            let length = x.hypot(z);
            (length > 0.01).then(|| (x / length, z / length))
        })
        .unwrap_or((1.0, 0.0))
}

/// Writes the position the controller's move reads: three floats and a zero word.
fn write_position(arg: u64, pos: [f32; 3]) -> bool {
    let mut b = [0u8; 16];
    for (i, p) in pos.iter().enumerate() {
        b[i * 4..i * 4 + 4].copy_from_slice(&p.to_le_bytes());
    }
    mem::write_bytes(arg, 0, &b)
}

fn read_vec3_f32(base: u64, off: u64) -> Option<[f32; 3]> {
    Some([mem::read(base, off)?, mem::read(base, off + 4)?, mem::read(base, off + 8)?])
}

fn read_vec3_f64(base: u64, off: u64) -> Option<[f64; 3]> {
    Some([mem::read(base, off)?, mem::read(base, off + 8)?, mem::read(base, off + 16)?])
}

/// Link's character controller from his components (`game_player_controller`): the one OneShotPhysicsCctChangePosition
/// moves, `None` when the chain is not there or ends at something else.
#[must_use]
pub fn player_controller(components: u64) -> Option<u64> {
    let mut p = components;
    for off in layout::CONTROLLER_CHAIN {
        p = mem::read_ptr(p, off)?;
    }
    (mem::read::<u64>(p, 0) == Some(layout::CONTROLLER_VTABLE)).then_some(p)
}

/// Whether the controller's position change is this build's named move (its vtable's slot holds it).
fn controller_moves() -> bool {
    Location::actors_cctChangePosition
        .func()
        .is_some_and(|f| mem::read::<u64>(layout::CONTROLLER_VTABLE, layout::CONTROLLER_MOVE_SLOT) == Some(f.0))
}

/// Link's facing (`actor` his): `atan2` of his facing's x and z in radians, 0 toward +z, as the flight takes it; `None`
/// when not read or not a number.
fn link_facing(actor: u64) -> Option<f32> {
    let x = layout::ACTOR_FACING_X.read(actor)?;
    let z = layout::ACTOR_FACING_Z.read(actor)?;
    let yaw = x.atan2(z);
    (yaw.is_finite() && (x != 0.0 || z != 0.0)).then_some(yaw)
}

/// Writes a yaw rotation (about y, radians, 0 toward +z) as a contiguous 3x3 by rows below `sp` for
/// `cct_change_rotation`: its 16-byte-aligned address, or `None` when the stack cannot hold it.
fn write_yaw_3x3(sp: u64, yaw: f32) -> Option<u64> {
    let arg = sp.checked_sub(crate::layout::actors::BELOW_STACK)? & !0xf;
    let (s, c) = yaw.sin_cos();
    let m = [c, 0.0, s, 0.0, 1.0, 0.0, -s, 0.0, c];
    let mut b = [0u8; crate::layout::actors::BELOW_STACK_SIZE];
    for (i, v) in m.iter().enumerate() {
        b[i * 4..i * 4 + 4].copy_from_slice(&v.to_le_bytes());
    }
    mem::write_bytes(arg, 0, &b).then_some(arg)
}

/// A replay's Follow pin: Link set at `pos` by the actor's own direct set (`SeqOneShotSetPlayerPos`'s: no sweep, shown two
/// updates on), his velocity set to `vel` on his controller and its body (left to the controller, a fall's speed
/// grew at every update while he was set back), and when `face` is present both his controller
/// (`OneShotCctChangeRotation`) and his pose ([`flight_pose`]) turned to it so his facing follows the route smoothly
/// instead of fighting un-synchronized stick input at variable frame rates.
fn pin_link(g: &mut GuestCtx<'_>, actor: u64, pos: [f32; 3], vel: [f32; 3], face: Option<f32>) -> bool {
    let arg = g.sp().wrapping_sub(layout::PUT_GAP);
    if !write_position(arg, pos) || crate::call::actors::set_position_direct(g, actor, arg).is_err() {
        return false;
    }
    let controller = crate::actors::controller_with(
        actor,
        crate::layout::actors::CCT_SET_VELOCITY_SLOT,
        Location::actors_cctSetVelocity,
    );
    if let Some(c) = controller
        && write_position(arg, vel)
    {
        let _ = crate::call::actors::cct_set_velocity(g, c, arg);
    }
    if let Some(body) = crate::player::cct_body(actor)
        && write_position(arg, vel)
    {
        let _ = crate::call::actors::body_set_velocity(g, body, arg);
    }
    if let Some(yaw) = face.filter(|f| f.is_finite() && actor != 0) {
        let turner = crate::actors::controller_with(
            actor,
            crate::layout::actors::CCT_CHANGE_ROTATION_SLOT,
            Location::actors_cctChangeRotation,
        );
        if let Some(c) = turner
            && let Some(rot_arg) = write_yaw_3x3(g.sp(), yaw)
        {
            let _ = crate::call::actors::cct_change_rotation(g, c, rot_arg);
        }
        set_hold(|h| {
            h.pose_actor = actor;
            h.yaw = yaw;
        });
    }
    true
}

/// (issue 1113, `HOS_INPUT_SYNC`) Link put at `pos` through the game's own move of his character controller, as
/// Mark and Return do, so his physics body moves with him (`game_put_link`); `false` when the controller or the move is
/// not there.
/// With `face`, Link (`actor`) is turned to it as the flight turns him: the rotation the move gives his controller
/// ([`flight_rotation`]) and his pose once ([`flight_pose`]) are that yaw.
pub fn put_link(g: &mut GuestCtx<'_>, actor: u64, components: u64, pos: [f32; 3], face: Option<f32>) -> bool {
    let Some(controller) = player_controller(components) else { return false };
    if !controller_moves() {
        return false;
    }
    let arg = g.sp().wrapping_sub(layout::PUT_GAP);
    if !write_position(arg, pos) {
        return false;
    }
    let turn = face.filter(|f| f.is_finite() && actor != 0);
    set_hold(|h| {
        h.pose_actor = if turn.is_some() { actor } else { 0 };
        h.controller = if turn.is_some() { controller } else { 0 };
        h.yaw = turn.unwrap_or(h.yaw);
    });
    let lr = g.lr();
    let _ = calls::cct_change_position(g, controller, arg, lr);
    set_hold(|h| h.controller = 0);
    true
}

// ---- the flight's turn of Link ----

/// The flight's yaw as the rows of a rotation about y, written into a pose matrix (rows of four floats, the first
/// three the rotation).
fn write_rotation(matrix: u64, yaw: f32) {
    let (s, c) = yaw.sin_cos();
    let rows = [[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]];
    for (r, row) in rows.iter().enumerate() {
        let mut b = [0u8; 12];
        for (i, v) in row.iter().enumerate() {
            b[i * 4..i * 4 + 4].copy_from_slice(&v.to_le_bytes());
        }
        let _ = mem::write_bytes(matrix, r as u64 * layout::ROTATION_ROW_STRIDE, &b);
    }
}

/// player.flightRotation (`hos_game_flight_rotation`): while the flight moves Link's controller, the rotation it is
/// given is the flight's yaw.
pub fn flight_rotation(controller: u64, matrix: u64) {
    let h = hold();
    if controller != 0 && h.controller == controller {
        write_rotation(matrix, h.yaw);
    }
}

/// player.pose (`hos_game_flight_pose`): once after the flight moved him, Link's pose is turned to the flight's yaw.
pub fn flight_pose(actor: u64, matrix: u64) {
    let h = hold();
    if actor != 0 && h.pose_actor == actor {
        set_hold(|h| h.pose_actor = 0);
        write_rotation(matrix, h.yaw);
    }
}

// ---- Movement speed ----

/// Link's controller while a speed rate of his (Movement speed's times the mods') is not 1x or his gait is classed
/// (0: none), as his last update saw it.
static SPEED_CONTROLLER: AtomicU64 = AtomicU64::new(0);
/// The speed rates his last update saw, as f32 bits: with no gait, then walking, running, sprinting ([`speed_rates`]).
static SPEED_NOW: [AtomicU32; 4] = [const { AtomicU32::new(1.0_f32.to_bits()) }; 4];
/// His own run for his age as his last update saw it, in metres a second, as f32 bits: 0 when not known (another
/// build, no flags), and his gait is not classed then.
static RUN_NOW: AtomicU32 = AtomicU32::new(0);
/// Link's updates counted (each one's [`Tools::player_speed`]): the age of the gait in [`GAIT_SEEN`].
static LINK_UPDATES: AtomicU64 = AtomicU64::new(0);
/// His gait as a speed site last classed it: the update it was classed in ([`LINK_UPDATES`]) shifted left 2, and the
/// gait (0 none, 1 + [`Gait::index`]); [`GAIT_NEVER`] before the first.
static GAIT_SEEN: AtomicU64 = AtomicU64::new(GAIT_NEVER);
const GAIT_NEVER: u64 = u64::MAX;
/// The speed [`GAIT_SEEN`]'s gait was classed from, in metres a second, as f32 bits (for the log).
static GAIT_SPEED: AtomicU32 = AtomicU32::new(0);

/// Whether a mod wants Link's gait (the API's [`set_gait_wanted`]): only then is it classed, his age read and his
/// controller found for it at his update. Off by default.
static GAIT_WANTED: AtomicBool = AtomicBool::new(false);

/// Sets whether a mod wants Link's gait (default no): a mod requires `player.state.gait` or holds a rate for a gait
/// (`api::services::actors`). While none does, his update reads nothing for it and the speed sites class nothing.
pub fn set_gait_wanted(wanted: bool) {
    GAIT_WANTED.store(wanted, Ordering::Relaxed);
}

/// Whether a mod wants Link's gait ([`set_gait_wanted`]).
#[must_use]
pub fn gait_wanted() -> bool {
    GAIT_WANTED.load(Ordering::Relaxed)
}

/// Link's run for the speed sites to class his gait against at his update: `own`'s (his own speeds, [`own_speeds`])
/// while his gait is `wanted`, else 0 (nothing classed) with `own` not read.
fn run_for_gait(wanted: bool, own: impl FnOnce() -> Option<(f32, f32)>) -> f32 {
    if wanted { own().map_or(0.0, |(run, _)| run) } else { 0.0 }
}

/// Below this speed, in metres a second, Link is not moving (no gait).
pub const GAIT_STILL: f32 = 0.05;
/// From this share of his run on, he runs (below it he walks).
pub const GAIT_RUN_FROM: f32 = 0.8;
/// From this share of his run on, he sprints: between his run (1) and the game's sprint (1.18 his run).
pub const GAIT_SPRINT_FROM: f32 = 1.09;

/// Whether this is the build whose speeds Longshot knows (`layout::SPEEDS_BUILD`): on another, his gait is not classed
/// and [`own_speeds`] is `None`.
#[must_use]
pub fn speeds_known() -> bool {
    host_sys::info::build_id() == layout::SPEEDS_BUILD
}

/// Link's own run and sprint for his age now, in metres a second, before Movement speed and any mod's rate: `None` on
/// another build, or when his age cannot be read (no flags yet).
#[must_use]
pub fn own_speeds() -> Option<(f32, f32)> {
    if !speeds_known() {
        return None;
    }
    let child = crate::state::child(GameData::current()?)?;
    let run = if child { layout::RUN_CHILD } else { layout::RUN_ADULT };
    Some((run, run * layout::SPRINT_OF_RUN))
}

/// Link's gait at a speed of `per_second` (metres a second, either way) given his own `run` and whether the player
/// steers him: `None` when not steered, slower than [`GAIT_STILL`], faster than [`SPEED_SCALED_MAX`] (a ledge climb's
/// frame), not a number, or with no run known; else by its share of his run ([`GAIT_RUN_FROM`], [`GAIT_SPRINT_FROM`]).
#[must_use]
pub fn gait_of(per_second: f32, run: f32, steering: bool) -> Option<Gait> {
    let speed = per_second.abs();
    // (NaN is in no range)
    if !steering || run.is_nan() || run <= 0.0 || !(GAIT_STILL..=SPEED_SCALED_MAX).contains(&speed) {
        return None;
    }
    let share = speed / run;
    Some(if share < GAIT_RUN_FROM {
        Gait::Walk
    } else if share < GAIT_SPRINT_FROM {
        Gait::Run
    } else {
        Gait::Sprint
    })
}

/// [`GAIT_SEEN`]'s value for `gait` classed at Link's update `update`.
fn gait_word(update: u64, gait: Option<Gait>) -> u64 {
    (update << 2) | gait.map_or(0, |g| g.index() as u64 + 1)
}

/// Link's gait now: as a speed site classed it in his last update or the one before, `None` when not moving or not
/// steered (or none classed in those two: in the air, a ledge's climb, a cutscene, no Link), and always `None` while
/// no mod wants it ([`gait_wanted`]) or on a build whose speeds are not known ([`speeds_known`]).
#[must_use]
pub fn gait_now() -> Option<Gait> {
    let seen = GAIT_SEEN.load(Ordering::Relaxed);
    if seen == GAIT_NEVER || !gait_wanted() || !speeds_known() {
        return None;
    }
    if LINK_UPDATES.load(Ordering::Relaxed).wrapping_sub(seen >> 2) > 1 {
        return None;
    }
    match seen & 3 {
        0 => None,
        n => Gait::ALL.get(usize::try_from(n - 1).ok()?).copied(),
    }
}

/// The fake game's Link moving at `gait` from now (`game.setGait` in a mod's test): [`gait_now`] answers it until
/// Link's next updates, which the fake game never makes.
#[cfg(any(test, feature = "fake"))]
pub fn set_gait_for_test(gait: Option<Gait>) {
    GAIT_SEEN.store(gait_word(LINK_UPDATES.load(Ordering::Relaxed), gait), Ordering::Relaxed);
}

/// How a speed site gives its speed.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SpeedUnit {
    /// Metres a frame (player.speedMove, player.speedMoveOther).
    PerFrame,
    /// Metres a second (player.speedSet, player.speedSetComponent).
    PerSecond,
}

/// The fastest speed scaled, in metres a second: his run is 4.5, and a ledge climb sets some 55 for a frame, which
/// scaled threw him past the ledge.
pub const SPEED_SCALED_MAX: f32 = 15.0;

/// A speed scaled by Link's speed rate: `None` (left as it is) above [`SPEED_SCALED_MAX`] or not a number.
#[must_use]
pub fn scaled_speed(speed: f32, rate: f32, unit: SpeedUnit) -> Option<f32> {
    // (NaN is not <= anything: left alone)
    (per_second(speed, unit).abs() <= SPEED_SCALED_MAX).then_some(speed * rate)
}

/// A character controller's forward speed being set (`hos_game_cct_speed`, s0): for Link's, his gait classed from the
/// game's own speed (before any scaling, on the build whose speeds are known: [`gait_of`]) and kept for [`gait_now`];
/// then the speed scaled by his speed rate for that gait (Movement speed's times the mods' on every path and the mods'
/// for the gait) while it is not 1x and the player steers him (a scene's walk, as the one into a map, keeps its pace),
/// the physics step moving him by it with its collisions. The gait and its rate come from the same speed, so a rate
/// for a gait is on his speed from the call that classes him so. Every other controller as it is.
#[allow(clippy::float_cmp, reason = "1 exactly is his own speed")]
pub fn cct_speed(g: &mut GuestCtx<'_>, controller: u64, unit: SpeedUnit) {
    if controller == 0 || controller != SPEED_CONTROLLER.load(Ordering::Relaxed) {
        return;
    }
    let speed = g.vreg_f32(0);
    let steering = host_sys::input::move_stick_held();
    let run = f32::from_bits(RUN_NOW.load(Ordering::Relaxed));
    let gait = if run > 0.0 {
        let gait = gait_of(per_second(speed, unit), run, steering);
        GAIT_SPEED.store(per_second(speed, unit).abs().to_bits(), Ordering::Relaxed);
        GAIT_SEEN.store(gait_word(LINK_UPDATES.load(Ordering::Relaxed), gait), Ordering::Relaxed);
        gait
    } else {
        None
    };
    let rate = f32::from_bits(SPEED_NOW[gait.map_or(0, |g| g.index() + 1)].load(Ordering::Relaxed));
    if rate == 1.0 || !(SPEED_RATE_MIN..=SPEED_RATE_MAX).contains(&rate) || !steering {
        return;
    }
    if let Some(s) = scaled_speed(speed, rate, unit) {
        g.set_vreg_f32(0, s);
    }
}

/// A speed site's speed in metres a second (a frame is 1/60 s, as [`scaled_speed`] takes it).
fn per_second(speed: f32, unit: SpeedUnit) -> f32 {
    speed * if unit == SpeedUnit::PerFrame { 60.0 } else { 1.0 }
}

// ---- the gameplay camera and the free camera ----

/// Camera zero's view (`game_gameplay_view`), whatever its type; `None` when the cameras are not there.
#[must_use]
pub fn gameplay_view() -> Option<u64> {
    let holder = mem::read_ptr(layout::CAMERA_HOLDER, 0)?;
    let manager = mem::read_ptr(holder, 0)?;
    if layout::CAMERA_COUNT.read(manager).unwrap_or(0) == 0 {
        return None;
    }
    let cameras = layout::CAMERA_LIST.read_ptr(manager)?;
    let camera = mem::read_ptr(cameras, 0)?;
    layout::CAMERA_VIEW.read_ptr(camera)
}

/// Whether the view at `view` is of the gameplay view's type.
#[must_use]
pub fn is_gameplay_view(view: u64) -> bool {
    view != 0 && mem::read::<u64>(view, 0) == Some(layout::VIEW_VTABLE)
}

/// The nearest float no further from 0 than the double (the float nearest to pi is above it, and the relay refuses
/// an angle above pi).
#[must_use]
pub fn float_within(v: f64) -> f32 {
    let f = v as f32;
    if f64::from(f).abs() > v.abs() { f32::from_bits(f.to_bits() - 1) } else { f }
}

/// The view's yaw and pitch in radians from its eye and target (`game_camera_angles`), as the control bridge's camera
/// is: yaw 0 toward +z and pi/2 toward +x, in [-pi, pi]; pitch 0 level, positive looking up, in [-pi/2, pi/2]. (Not
/// the view's fields at +0x1a4 and +0x18c: they read 0.0 all through a game.) `None` when the view has no direction
/// (straight up or down, the eye on the target) or a value no place has.
#[must_use]
pub fn camera_angles(view: u64) -> Option<(f32, f32)> {
    let eye = read_vec3_f64(view, layout::VIEW_EYE)?;
    let target = read_vec3_f64(view, layout::VIEW_TARGET)?;
    let (x, y, z) = (target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]);
    if !(x.is_finite() && y.is_finite() && z.is_finite()) || x * x + z * z <= 1e-9 {
        return None;
    }
    Some((float_within(x.atan2(z)), float_within(y.atan2(x.hypot(z)))))
}

/// The axes of an eye turned by `yaw` and `pitch` (yaw 0 toward +z; pitch positive looking up): its right, up and
/// back.
#[must_use]
pub fn view_axes(yaw: f64, pitch: f64) -> [[f64; 3]; 3] {
    let (sy, cy) = yaw.sin_cos();
    let (sp, cp) = pitch.sin_cos();
    [[cy, 0.0, -sy], [-sp * sy, cp, -sp * cy], [cp * sy, sp, cp * cy]]
}

/// The view matrix of an eye with those axes, as the game lays it out (`game_write_view`): world to view, row-major
/// 3x4 floats, rows right, up and back, column 3 `-dot(row, eye)`.
#[must_use]
pub fn view_matrix(eye: [f64; 3], axes: [[f64; 3]; 3]) -> [f32; 12] {
    let mut m = [0f32; 12];
    for (row, axis) in axes.iter().enumerate() {
        m[row * 4] = axis[0] as f32;
        m[row * 4 + 1] = axis[1] as f32;
        m[row * 4 + 2] = axis[2] as f32;
        m[row * 4 + 3] = (-(axis[0] * eye[0] + axis[1] * eye[1] + axis[2] * eye[2])) as f32;
    }
    m
}

fn write_matrix(out: u64, m: &[f32; 12]) {
    let mut b = [0u8; 48];
    for (i, v) in m.iter().enumerate() {
        b[i * 4..i * 4 + 4].copy_from_slice(&v.to_le_bytes());
    }
    let _ = mem::write_bytes(out, 0, &b);
}

/// The free camera's state: the view it flies, when it last did, its eye and its angles.
#[derive(Debug)]
struct FreeCamera {
    active_view: u64,
    last_tick: i64,
    eye: [f64; 3],
    yaw: f64,
    pitch: f64,
}

static FREE: Mutex<FreeCamera> =
    Mutex::new(FreeCamera { active_view: 0, last_tick: 0, eye: [0.0; 3], yaw: 0.0, pitch: 0.0 });

impl FreeCamera {
    /// The free camera's step (`game_build_free_view`): `view` the one it flies (0: off, it lets go), its matrix
    /// written at `out`. It starts from the game's eye, looking where the game looked, and flies with the host's
    /// free-camera input while the game has the input.
    fn step(&mut self, view: u64, out: u64) {
        let now = host_sys::time::now_ns();
        let elapsed = now - self.last_tick;
        if view == 0 {
            self.active_view = 0;
            return;
        }
        if self.active_view != view || elapsed > 500_000_000 {
            let eye = read_vec3_f64(view, layout::VIEW_EYE);
            let (Some(eye), Some(target)) = (eye, read_vec3_f64(view, layout::VIEW_TARGET)) else { return };
            let (x, y, z) = (eye[0] - target[0], eye[1] - target[1], eye[2] - target[2]);
            self.eye = eye;
            self.yaw = x.atan2(z);
            self.pitch = y.atan2(x.hypot(z));
            self.active_view = view;
            log::info(&format!("cheats: free camera at {:.2} {:.2} {:.2}", eye[0], eye[1], eye[2]));
        }
        self.last_tick = now;
        let dt = if elapsed > 0 && elapsed < 100_000_000 { elapsed as f64 * 1e-9 } else { 0.0 };
        let control = !host_sys::input::pads_taken();
        let (input, height) = if control { host_sys::input::free_camera_axes() } else { (0, 0) };
        let axis = |shift: u32| f64::from((input >> shift) as i16) / 32767.0;
        if control {
            self.yaw -= 1.6 * dt * axis(32);
            self.pitch = (self.pitch - 1.2 * dt * axis(48)).clamp(-1.55, 1.55);
        }
        let axes = view_axes(self.yaw, self.pitch);
        if control {
            let fast = host_sys::input::key_down("Ctrl").unwrap_or(false);
            let step = dt * if fast { 30.0 } else { 8.0 };
            let (right, forward) = (axis(0), axis(16));
            let keys = key_axis("PageUp", "PageDown");
            self.eye[1] += step * f64::from(if keys != 0 { keys } else { height });
            for ((e, r), f) in self.eye.iter_mut().zip(axes[0]).zip(axes[2]) {
                *e += step * (right * r - forward * f);
            }
        }
        write_matrix(out, &view_matrix(self.eye, axes));
    }
}

/// A script mod's camera override, at the free camera's place (`game_mod_view`): the game's eye and target recorded,
/// and the override's view written in place of the game's matrix. `true` when it wrote one.
fn mod_view(view: u64) -> bool {
    if !crate::camera::active() {
        return false;
    }
    let (Some(eye), Some(target)) = (read_vec3_f64(view, layout::VIEW_EYE), read_vec3_f64(view, layout::VIEW_TARGET))
    else {
        return false;
    };
    if !eye.iter().chain(&target).all(|v| v.is_finite()) {
        return false;
    }
    let Some((oe, ot)) = crate::camera::view_hook(eye, target) else { return false };
    let (x, y, z) = (oe[0] - ot[0], oe[1] - ot[1], oe[2] - ot[2]);
    let axes = crate::camera::rolled(view_axes(x.atan2(z), y.atan2(x.hypot(z))), crate::camera::roll());
    write_matrix(view + layout::VIEW_MATRIX, &view_matrix(oe, axes));
    true
}

/// The view matrix the frame is drawn with, once every writer has had its turn (the game's, the free camera's or a
/// mod's), for the mods' world roots and projections (`game_record_matrix`). With nothing watched, one load.
fn record_matrix(view: u64) {
    let want_mod = crate::camera::active();
    let want_focal = crate::camera::focal_wanted();
    if !want_mod && !want_focal {
        return;
    }
    let mut m = [0f32; 12];
    for (i, v) in m.iter_mut().enumerate() {
        let Some(f) = mem::read::<f32>(view, layout::VIEW_MATRIX + 4 * i as u64) else { return };
        *v = f;
    }
    if want_mod {
        crate::camera::matrix_hook(&m);
    }
    if want_focal {
        crate::camera::focal_matrix_hook(&m);
    }
}

/// camera.view (`hos_game_free_view`): each view the game builds, after its own camera update. Only camera zero's
/// gameplay view (the same matrix routine serves other cameras): a mod's view wins over the free camera (which starts
/// again after it), then the free camera's, then the matrix is recorded for the mods.
pub fn free_view(view: u64) {
    if !is_gameplay_view(view) || gameplay_view() != Some(view) {
        return;
    }
    let mut fc = lock(&FREE);
    let out = view + layout::VIEW_MATRIX;
    if mod_view(view) {
        fc.step(0, out);
    } else {
        fc.step(if free_camera() { view } else { 0 }, out);
    }
    drop(fc);
    record_matrix(view);
}

// ---- the Cheats page's edits and the hour ----

/// A flag of the story's that holds the clock, and the value that lets it go.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct ClockLock {
    flag: u32,
    name: &'static str,
    free: bool,
}

/// The game's two locks on its clock (f_8347c020), each `Some` while its flag (as `flag` reads it) is at the value that
/// holds: at 6:00 until Link first comes to Hyrule Field, and at 20:00 on the first adult night. Neither holds while
/// the quest `Meet_DekuTree` (its `step`) is at Ready: the clock runs then, and the save's flags are left alone. A flag
/// not read holds nothing; a step not read is not Ready.
fn clock_locks(step: Option<i64>, flag: impl Fn(u32) -> Option<bool>) -> [Option<ClockLock>; 2] {
    if step == Some(i64::from(layout::STEP_READY)) {
        return [None; 2];
    }
    [
        ClockLock { flag: layout::ARRIVAL_FLAG, name: "HyruleField_ArriveEntrance", free: true },
        ClockLock { flag: travel::FIRST_NIGHT_FLAG, name: "HrlField_HasEnteredFirstTime_Adult", free: false },
    ]
    .map(|l| (flag(l.flag) == Some(!l.free)).then_some(l))
}

/// The world, while it has a clock and this game build the call that sets it.
fn world_with_clock() -> Option<u64> {
    mem::read_ptr(Location::state_world.addr(), 0)
        .and_then(|s| mem::read_ptr(s, 0))
        .filter(|&w| layout::SET_TIME.exists() && layout::WORLD_CLOCK.read_ptr(w).is_some())
}

/// Sets the world clock to `hour`:00 (`game_set_time`): `ExecuteWmSetTime` passes seconds since midnight to the world
/// manager.
pub fn set_time(g: &mut GuestCtx<'_>, hour: u32) {
    let Some(world) = world_with_clock() else {
        log::info("cheats: world clock unavailable");
        return;
    };
    let _ = calls::set_world_time(g, world, u64::from(hour) * 3600);
    log::info(&format!("cheats: requested {hour:02}:00"));
}

/// A pouch edit (`game_edit_pouch`): one of [`layout::POUCH_EDIT_ITEMS`] changed by -10 to 10, by its action code.
pub fn edit_pouch(g: &mut GuestCtx<'_>, code: i32) {
    let k = code - POUCH_ACTION;
    if k < 0 {
        return;
    }
    let delta = k % 32 - 10;
    let Some(name) = layout::POUCH_EDIT_ITEMS.get((k / 32) as usize) else { return };
    if delta == 0 || !(-10..=10).contains(&delta) {
        return;
    }
    if let Some(status) = travel::pouch_add(g, name, delta) {
        log::info(&format!("cheats: pouch {name} {delta:+} (event status {status})"));
    }
}

/// An Inventory page edit (`game_inventory_edit`): a song learned or forgotten (its saved flag; songs have no
/// quantity), an item unlocked (one) or relocked (all), or a quantity changed. An unlock of a thing Link holds, or a
/// relock of one he holds not, does nothing. A mask returns whichever mask is in
/// the shared slot first, and is added as `Item_Mask_X`, as the shop does, and removed under whichever spelling holds
/// it. Whether the game took it (one that asks for what is so already counts; a bottle in use is not taken).
pub fn inventory_edit(g: &mut GuestCtx<'_>, item: usize, op: u32) -> bool {
    let Some(&name) = travel::INVENTORY_ITEMS.get(item) else { return false };
    if name == travel::RUPEE_ITEM {
        if op >= 128 || op == 64 {
            return op == 64;
        }
        let Some(cap) = travel::rupee_cap() else {
            log::info("cheats: rupees: the wallet's size isn't set yet (PlayerStatus.MaxRupee), edit refused");
            return false;
        };
        let Some(have) = travel::rupee_balance() else { return false };
        let delta = op as i32 - 64;
        let target = (have + delta).clamp(0, cap);
        if target == have {
            return true;
        }
        // Queue through the game's Int adder so both live rupees and the save copy update (#2717).
        if GameData::current()
            .is_none_or(|m| m.add_int_queued(g, crate::layout::player::FLAG_RUPEES, target - have).is_err())
        {
            log::info("cheats: rupees: Int adder unavailable");
            return false;
        }
        log::info(&format!("cheats: inventory {name} {delta:+} (had {have}, target {target})"));
        return true;
    }
    let have = travel::item_count(g, name);
    let n = |v: Option<i32>| v.unwrap_or(-1);
    if let Some(song) = travel::song_flag(name) {
        let Some(have) = have.filter(|_| matches!(op, INVENTORY_TOGGLE | INVENTORY_UNLOCK | INVENTORY_RELOCK)) else {
            return false;
        };
        if (op == INVENTORY_UNLOCK && have != 0) || (op == INVENTORY_RELOCK && have == 0) {
            return true;
        }
        let mgr = GameData::current();
        // (a song forgotten here is no save loaded: the items' watch is told)
        crate::items::note_edit(crate::items::Edited::Switch(song), have == 0);
        // the game's own setter alone, which queues the value in play and the save's copy for its next update: with the
        // value in play written here first, the game would drop the queued change and the save's copy with it
        if mgr.is_none_or(|m| m.set_bool_queued(g, song, have == 0).is_err()) {
            log::info(&format!("cheats: song {name}: learned flag unavailable"));
            return false;
        }
        log::info(&format!(
            "cheats: song {name} {} (had {have}, from the game's next update)",
            if have != 0 { "relocked" } else { "unlocked" },
        ));
        return true;
    }
    let alias = travel::mask_alias(name);
    let Some(have) = have else { return false };
    let mut delta = if op == INVENTORY_TOGGLE {
        if have > 0 { -have } else { 1 }
    } else if op == INVENTORY_UNLOCK {
        i32::from(have <= 0)
    } else if op == INVENTORY_RELOCK {
        -have.max(0)
    } else if op < 128 {
        op as i32 - 64
    } else {
        0
    };
    if delta == 0 {
        return true;
    }
    if alias.is_some() && delta > 0 {
        // return whichever mask is in the slot first
        for (i, other) in travel::INVENTORY_ITEMS.iter().enumerate() {
            let Some(other_alias) = travel::mask_alias(other).filter(|_| i != item) else { continue };
            for spelling in [*other, other_alias.as_str()] {
                if let Some(held) = travel::pouch_count(g, spelling).filter(|&h| h > 0) {
                    let status = n(travel::pouch_change(g, spelling, -held));
                    log::info(&format!("cheats: inventory returned {spelling} (status {status})"));
                }
            }
        }
        delta = 1;
    }
    if name == travel::BOTTLE_ITEM && delta < 0 {
        // (the slots: the game's pouch can't take a bottle away)
        return travel::bottles_remove(g, -delta) == Some(-delta);
    }
    let mut result = None;
    match &alias {
        Some(alias) if delta < 0 => {
            // remove under whichever spelling holds it
            for spelling in [name, alias.as_str()] {
                if let Some(held) = travel::pouch_count(g, spelling).filter(|&h| h > 0) {
                    result = travel::pouch_change(g, spelling, -held);
                }
            }
        }
        // (masks are added as Item_Mask_X, as the shop does)
        Some(alias) => result = travel::pouch_add(g, alias, delta),
        None => result = travel::pouch_add(g, name, delta),
    }
    log::info(&format!(
        "cheats: inventory {name} {delta:+} (had {have}, now {}, event status {})",
        n(travel::item_count(g, name)),
        n(result)
    ));
    crate::items::pouch_took(result)
}

// ---- the engine callbacks ----

/// player.update (before the movement update's `tbnz w8, #1`): the actor in x19.
pub(crate) fn on_player_update(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let actor = g.x(19);
    player_update(g, actor);
    0
}

/// player.pose (before +0x198, where the update's two paths meet): the actor in x19 and its pose matrix in x25.
pub(crate) fn on_player_pose(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    flight_pose(g.x(19), g.x(25));
    0
}

/// player.flightRotation (before the blr): the controller in x0 and its matrix in x1.
pub(crate) fn on_player_flight_rotation(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    flight_rotation(g.x(0), g.x(1));
    0
}

/// camera.view (before the head of the views' loop): the view in x20, each time round.
pub(crate) fn on_camera_view(cx: &mut SiteCx<'_, '_>) -> i32 {
    free_view(cx.guest().x(20));
    0
}

/// player.speedMove (after Link's move takes the controller): x0 the controller, s0 in metres a frame.
pub(crate) fn on_player_speed_move(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let controller = g.x(0);
    cct_speed(g, controller, SpeedUnit::PerFrame);
    0
}

/// player.speedMoveOther (the move's other path): as player.speedMove.
pub(crate) fn on_player_speed_move_other(cx: &mut SiteCx<'_, '_>) -> i32 {
    on_player_speed_move(cx)
}

/// player.speedSet (the setter's entry): x0 the controller, s0 in metres a second.
pub(crate) fn on_player_speed_set(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let controller = g.x(0);
    cct_speed(g, controller, SpeedUnit::PerSecond);
    0
}

/// player.speedSetComponent (after the component's controller is taken): as player.speedSet.
pub(crate) fn on_player_speed_set_component(cx: &mut SiteCx<'_, '_>) -> i32 {
    on_player_speed_set(cx)
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    const MEM: u64 = 0x8000_0000;

    /// The flight's double-tap waits while the game's pause menu is up: there B (Back, the flight's Jump with the
    /// game's Swap Jump Controls on) is the menu's, and two presses of it must not take off.
    #[test]
    fn the_flight_waits_out_the_game_s_menus() {
        let _menus = lock(&crate::menus::PAUSE_TESTS);
        crate::menus::forget_screens();
        fake::reset();
        crate::locations::fake::reset();
        fake::set_now(1);
        crate::session::note_player_seen();
        assert!(flight_shortcut_ready(), "Link in play");
        crate::menus::note_screen(crate::layout::menus::PAUSE_SCREEN_VTABLE);
        assert!(!flight_shortcut_ready(), "the pause menu up");
        fake::advance(220_000_000);
        crate::session::note_player_seen();
        assert!(flight_shortcut_ready(), "the pause menu closed");
        crate::menus::forget_screens();
    }

    #[test]
    fn action_codes_round_trip_in_the_cs_order() {
        for a in [
            Action::Mark,
            Action::Return,
            Action::SetHour(0),
            Action::SetHour(23),
            Action::PouchEdit(200),
            Action::PouchEdit(998),
            Action::AgeSwitch,
            Action::Teleport(0),
            Action::Teleport(30),
            Action::Inventory { item: 0, op: 64 },
            Action::Inventory { item: travel::INVENTORY_ITEMS.len() - 1, op: INVENTORY_TOGGLE },
        ] {
            assert_eq!(Action::from_code(a.code()), Some(a), "{a:?}");
        }
        assert_eq!(Action::from_code(0), None);
        assert_eq!(Action::from_code(124), None, "no hour 24");
        assert_eq!(Action::from_code(1), None);
        // (past the Inventory page's codes: a teleport to no destination, as the C reads it)
        let past = INVENTORY_ACTION + 256 * travel::INVENTORY_ITEMS.len() as i32;
        assert_eq!(Action::from_code(past), Some(Action::Teleport((past - TELEPORT_ACTION) as usize)));
    }

    #[test]
    fn the_flight_steers_along_the_camera() {
        // (the stick full right, the camera's right along +x: Link goes +x; forward with it: -z, the view's back)
        let right = u64::from(32767u16);
        assert_eq!(steer(right, 0, (1.0, 0.0)), [1.0, 0.0, 0.0]);
        let forward = u64::from(32767u16) << 16;
        assert_eq!(steer(forward, 0, (1.0, 0.0)), [0.0, 0.0, -1.0]);
        let climb = u64::from(1u16) << 32;
        assert_eq!(steer(climb, 0, (1.0, 0.0))[1], 1.0);
        assert_eq!(steer(climb, -1, (1.0, 0.0))[1], -1.0, "the keys win over the climb");
    }

    #[test]
    fn a_flight_step_eases_and_turns_at_most_8_radians_a_second() {
        let mut f = Tools::new().flight;
        step_flight(&mut f, [1.0, 0.0, 0.0], 0.05);
        assert!(f.velocity[0] > 0.0 && f.velocity[0] < 4.0);
        assert!(f.target[0] > 0.0);
        assert!((f.yaw - 0.4).abs() < 1e-6, "turned 8 * dt toward +x");
        assert!(moved_away([3.0, 0.0, 0.0], [0.0, 0.0, 0.0]));
        assert!(!moved_away([1.0, 1.0, 1.0], [0.0, 0.0, 0.0]));
        assert!((remainder(7.0, TAU) - 0.716_814_7).abs() < 1e-5);
        assert!((remainder(-4.0, TAU) - 2.283_185_3).abs() < 1e-5);
    }

    #[test]
    fn movement_speed_scales_only_walking_speeds() {
        assert_eq!(scaled_speed(4.5, 2.0, SpeedUnit::PerSecond), Some(9.0));
        assert_eq!(scaled_speed(55.0, 2.0, SpeedUnit::PerSecond), None, "a ledge climb's frame");
        assert_eq!(scaled_speed(0.2, 1.5, SpeedUnit::PerFrame), Some(0.3));
        assert_eq!(scaled_speed(0.3, 1.5, SpeedUnit::PerFrame), None, "18 m/s");
        assert_eq!(scaled_speed(f32::NAN, 2.0, SpeedUnit::PerSecond), None);
        assert_eq!(scaled_speed(4.5, 0.5, SpeedUnit::PerSecond), Some(2.25), "a mod's rate below 1 slows him");
    }

    /// The speed rates' statics are the process's: the tests that set them take turns.
    fn speed_lock() -> std::sync::MutexGuard<'static, ()> {
        static LOCK: Mutex<()> = Mutex::new(());
        lock(&LOCK)
    }

    /// The mods' speed rates multiply Movement speed's, all of them together kept from a quarter to 4 times his own;
    /// Movement speed alone is as it was (100 to 400%), and a rate that is not a finite number above 0, or none, is 1.
    #[test]
    fn a_mods_speed_rate_multiplies_movement_speed_within_the_bounds() {
        let _turn = speed_lock();
        for percent in [100, 125, 150, 200, 300, 400] {
            assert_eq!(combined_speed_rate(percent, 1.0), percent as f32 / 100.0, "Movement speed alone, {percent}%");
        }
        assert_eq!(combined_speed_rate(100, 1.5), 1.5);
        assert_eq!(combined_speed_rate(200, 1.5), 3.0, "multiplied");
        assert_eq!(combined_speed_rate(300, 2.0), SPEED_RATE_MAX, "6x capped at 4x");
        assert_eq!(combined_speed_rate(200, 0.5), 1.0, "a slowing rate takes Movement speed back to his own");
        assert_eq!(combined_speed_rate(100, 0.25), SPEED_RATE_MIN);
        assert_eq!(combined_speed_rate(100, 0.25 * 0.5), SPEED_RATE_MIN, "two mods' slowing rates: a quarter at least");
        set_mod_speed_rates(2.5, [1.0, 1.5, 2.0]);
        assert_eq!(mod_speed_rates(), (2.5, [1.0, 1.5, 2.0]));
        for bad in [0.0, -1.0, f32::NAN, f32::INFINITY] {
            set_mod_speed_rates(bad, [bad, 2.0, bad]);
            assert_eq!(mod_speed_rates(), (1.0, [1.0, 2.0, 1.0]), "{bad} is none");
        }
        // (with no gait first, then each gait's: the mods' whole rate then)
        assert_eq!(speed_rates(100, 1.5, [1.5, 3.0, 0.75]), [1.5, 1.5, 3.0, 0.75]);
        assert_eq!(speed_rates(200, 1.5, [1.5, 3.0, 0.75]), [3.0, 3.0, SPEED_RATE_MAX, 1.5]);
        // (the mods' rates together from their logarithms: kept from 1/16 to 4, whatever their count)
        let ln = |r: f64, n: u32| r.ln() * f64::from(n);
        assert_eq!(mod_rate_of_logs(0.0), 1.0);
        assert_eq!(mod_rate_of_logs(ln(4.0, 64)), SPEED_RATE_MAX, "64 holds of 4x: 4x, no overflow");
        assert_eq!(mod_rate_of_logs(ln(0.25, 64)), MOD_RATES_MIN, "64 of 0.25x: no underflow");
        assert_eq!(mod_rate_of_logs(ln(4.0, 64) + ln(0.25, 64)), 1.0, "4x on every path, 0.25x for a gait: cancel");
        assert_eq!(mod_rate_of_logs(f64::NAN), 1.0);
        assert!((mod_rate_of_logs(2.0_f64.ln() + 1.5_f64.ln()) - 3.0).abs() < 1e-6);
        assert_eq!(combined_speed_rate(400, MOD_RATES_MIN), SPEED_RATE_MIN, "the least that matters at 400%");
        assert_eq!(speed_rates(100, 1.0, [1.0; 3]), [1.0; 4]);
        set_mod_speed_rates(1.0, [1.0; 3]);
        assert_eq!(mod_speed_rates(), (1.0, [1.0; 3]), "released");
    }

    /// Link's gait by the share of his run the game's speed is: a walk below 0.8, a run to 1.09, a sprint from there
    /// (the game's sprint is 1.18 his run); none when not steered, nearly still, past 15 m/s or with no run known.
    #[test]
    fn links_gait_is_classed_by_the_share_of_his_run() {
        let (child, adult) = (layout::RUN_CHILD, layout::RUN_ADULT);
        assert_eq!(gait_of(1.5, child, true), Some(Gait::Walk), "a slow walk");
        assert_eq!(gait_of(3.59, child, true), Some(Gait::Walk), "just below 0.8 of the child's run");
        assert_eq!(gait_of(3.61, child, true), Some(Gait::Run), "0.8 of it");
        assert_eq!(gait_of(child, child, true), Some(Gait::Run), "his run");
        assert_eq!(gait_of(child * 1.08, child, true), Some(Gait::Run));
        assert_eq!(gait_of(child * layout::SPRINT_OF_RUN, child, true), Some(Gait::Sprint), "the game's sprint");
        assert_eq!(gait_of(4.0, adult, true), Some(Gait::Walk), "below 0.8 of the adult's run");
        assert_eq!(gait_of(4.0, child, true), Some(Gait::Run), "0.89 of the child's");
        assert_eq!(gait_of(adult, adult, true), Some(Gait::Run));
        assert_eq!(gait_of(adult * layout::SPRINT_OF_RUN, adult, true), Some(Gait::Sprint));
        assert_eq!(gait_of(-adult, adult, true), Some(Gait::Run), "a speed backward is a speed");
        assert_eq!(gait_of(adult, adult, false), None, "not steered (a scene's walk)");
        assert_eq!(gait_of(0.04, adult, true), None, "still");
        assert_eq!(gait_of(0.0, adult, true), None);
        assert_eq!(gait_of(55.0, adult, true), None, "a ledge climb's frame");
        assert_eq!(gait_of(f32::NAN, adult, true), None);
        assert_eq!(gait_of(adult, 0.0, true), None, "no run known");
        assert_eq!(Gait::ALL.map(Gait::name), ["walk", "run", "sprint"]);
    }

    /// A speed site of Link's controller classes his gait from the game's own speed and scales that speed by the rate
    /// for that gait in the same call (no frame late); not steered, his speed is his own and he has no gait; another
    /// controller is left alone; a gait two updates old is none; on another build nothing is classed.
    #[test]
    fn a_speed_site_classes_links_gait_and_scales_by_its_rate_in_the_same_call() {
        let _turn = speed_lock();
        const CCT: u64 = 0x8100_0000;
        fake::reset();
        fake::set_build("test", layout::SPEEDS_BUILD);
        set_gait_wanted(true);
        let run = layout::RUN_CHILD;
        SPEED_CONTROLLER.store(CCT, Ordering::Relaxed);
        RUN_NOW.store(run.to_bits(), Ordering::Relaxed);
        // (Movement speed at 100%, no mod's rate on every path; 1.5 while he runs, 2 while he sprints)
        for (slot, r) in SPEED_NOW.iter().zip(speed_rates(100, 1.0, [1.0, 1.5, 2.0])) {
            slot.store(r.to_bits(), Ordering::Relaxed);
        }
        let site = |controller: u64, speed: f32, unit: SpeedUnit, held: bool| {
            fake::set_move_stick_held(held);
            let mut raw = guest::Ctx::zeroed();
            let mut g = GuestCtx::new(&mut raw);
            g.set_vreg_f32(0, speed);
            cct_speed(&mut g, controller, unit);
            (g.vreg_f32(0), gait_now())
        };
        assert_eq!(site(CCT, 2.0, SpeedUnit::PerSecond, true), (2.0, Some(Gait::Walk)), "a walk: no rate for it");
        assert_eq!(site(CCT, run, SpeedUnit::PerSecond, true), (run * 1.5, Some(Gait::Run)), "the run's rate at once");
        let sprint = run * layout::SPRINT_OF_RUN;
        assert_eq!(site(CCT, sprint, SpeedUnit::PerSecond, true), (sprint * 2.0, Some(Gait::Sprint)));
        assert_eq!(site(CCT, run / 60.0, SpeedUnit::PerFrame, true), (run / 60.0 * 1.5, Some(Gait::Run)), "a frame's");
        assert_eq!(site(CCT, run, SpeedUnit::PerSecond, false), (run, None), "not steered: his own, no gait");
        assert_eq!(site(CCT, 0.01, SpeedUnit::PerSecond, true), (0.01, None), "still");
        site(CCT, run, SpeedUnit::PerSecond, true);
        assert_eq!(site(CCT + 8, 2.0, SpeedUnit::PerSecond, true), (2.0, Some(Gait::Run)), "another's: left alone");
        // (an update with no speed set: the gait still his last update's; two: none)
        LINK_UPDATES.fetch_add(1, Ordering::Relaxed);
        assert_eq!(gait_now(), Some(Gait::Run), "from the update before");
        LINK_UPDATES.fetch_add(1, Ordering::Relaxed);
        assert_eq!(gait_now(), None, "two updates old");
        // (a rate on every path is on with no gait too)
        for (slot, r) in SPEED_NOW.iter().zip(speed_rates(100, 0.5, [0.5, 0.75, 1.0])) {
            slot.store(r.to_bits(), Ordering::Relaxed);
        }
        assert_eq!(site(CCT, 2.0, SpeedUnit::PerSecond, true), (1.0, Some(Gait::Walk)));
        assert_eq!(site(CCT, run, SpeedUnit::PerSecond, true), (run * 0.75, Some(Gait::Run)), "0.5 x 1.5");
        // (another build: his run is not known there, nothing classed, the rate on every path alone)
        RUN_NOW.store(0, Ordering::Relaxed);
        LINK_UPDATES.fetch_add(2, Ordering::Relaxed);
        assert_eq!(site(CCT, run, SpeedUnit::PerSecond, true), (run * 0.5, None));
        set_gait_for_test(Some(Gait::Sprint));
        assert_eq!(gait_now(), Some(Gait::Sprint));
        fake::set_build("test", "0000000000000000000000000000000000000000");
        assert_eq!(gait_now(), None, "never a gait on another build");
        assert_eq!(own_speeds(), None);
        SPEED_CONTROLLER.store(0, Ordering::Relaxed);
        for slot in &SPEED_NOW {
            slot.store(1.0_f32.to_bits(), Ordering::Relaxed);
        }
        GAIT_SEEN.store(GAIT_NEVER, Ordering::Relaxed);
        set_gait_wanted(false);
    }

    /// While no mod wants Link's gait, his update reads nothing for it (his run 0, his age not read) and the speed
    /// sites class nothing; a gait classed before reads none.
    #[test]
    fn nothing_is_classed_while_no_mod_wants_the_gait() {
        let _turn = speed_lock();
        fake::reset();
        fake::set_build("test", layout::SPEEDS_BUILD);
        assert!(!gait_wanted(), "off by default");
        assert_eq!(run_for_gait(false, || panic!("his age read with no mod wanting his gait")), 0.0);
        assert_eq!(run_for_gait(true, || Some((layout::RUN_ADULT, 6.0))), layout::RUN_ADULT);
        assert_eq!(run_for_gait(true, || None), 0.0, "his age not known");
        // (his update saw no run: the site of his controller classes nothing and leaves the speed)
        const CCT: u64 = 0x8200_0000;
        SPEED_CONTROLLER.store(CCT, Ordering::Relaxed);
        RUN_NOW.store(0, Ordering::Relaxed);
        GAIT_SEEN.store(GAIT_NEVER, Ordering::Relaxed);
        fake::set_move_stick_held(true);
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        g.set_vreg_f32(0, layout::RUN_CHILD);
        cct_speed(&mut g, CCT, SpeedUnit::PerSecond);
        assert_eq!(g.vreg_f32(0), layout::RUN_CHILD);
        assert_eq!(GAIT_SEEN.load(Ordering::Relaxed), GAIT_NEVER, "nothing classed");
        // (a gait classed while wanted reads none once no mod wants it)
        set_gait_wanted(true);
        set_gait_for_test(Some(Gait::Run));
        assert_eq!(gait_now(), Some(Gait::Run));
        set_gait_wanted(false);
        assert_eq!(gait_now(), None);
        SPEED_CONTROLLER.store(0, Ordering::Relaxed);
        GAIT_SEEN.store(GAIT_NEVER, Ordering::Relaxed);
    }

    #[test]
    fn angles_stay_within_the_relays_range() {
        let pi = std::f64::consts::PI;
        assert!(f64::from(float_within(pi)) <= pi);
        assert!(f64::from(float_within(-pi)) >= -pi);
        assert_eq!(float_within(0.5), 0.5);
    }

    #[test]
    fn the_view_matrix_is_the_games_layout() {
        // (yaw 0, level: right +x... as the game's rows: right, up, back; the eye's dot in column 3)
        let m = view_matrix([1.0, 2.0, 3.0], view_axes(0.0, 0.0));
        assert_eq!(m, [1.0, 0.0, 0.0, -1.0, 0.0, 1.0, 0.0, -2.0, 0.0, 0.0, 1.0, -3.0]);
    }

    #[test]
    fn camera_angles_come_from_the_eye_and_target() {
        fake::reset();
        fake::map(MEM, 0x200);
        let put = |off: u64, v: [f64; 3]| {
            for (i, x) in v.iter().enumerate() {
                fake::write(MEM + off + 8 * i as u64, &x.to_le_bytes());
            }
        };
        put(layout::VIEW_EYE, [0.0, 0.0, 0.0]);
        put(layout::VIEW_TARGET, [1.0, 0.0, 0.0]);
        let (yaw, pitch) = camera_angles(MEM).unwrap();
        assert!((f64::from(yaw) - std::f64::consts::FRAC_PI_2).abs() < 1e-6, "toward +x");
        assert_eq!(pitch, 0.0);
        put(layout::VIEW_TARGET, [0.0, 5.0, 0.0]);
        assert_eq!(camera_angles(MEM), None, "straight up");
    }

    #[test]
    fn the_flights_rotation_is_written_once_for_its_actor() {
        fake::reset();
        fake::map(MEM, 0x100);
        set_hold(|h| {
            h.pose_actor = 0x1234;
            h.yaw = 0.0;
        });
        flight_pose(0x9999, MEM);
        assert_eq!(fake::read(MEM, 4), [0; 4], "another actor's pose is left");
        flight_pose(0x1234, MEM);
        assert_eq!(fake::read(MEM, 4), 1f32.to_le_bytes(), "cos 0");
        assert_eq!(fake::read(MEM + layout::ROTATION_ROW_STRIDE + 4, 4), 1f32.to_le_bytes());
        assert_eq!(hold().pose_actor, 0, "once");
        flight_rotation(0, MEM + 0x80);
        assert_eq!(fake::read(MEM + 0x80, 4), [0; 4], "no controller held: nothing written");
    }

    #[test]
    fn follow_pin_turns_controller_and_pose_when_facing_is_given() {
        const STACK: u64 = 0x8400_0000;
        const SET_POS: u64 = 0x8500_0000;
        const SET_ROT: u64 = 0x8500_1000;
        fake::reset();
        crate::locations::fake::reset();
        set_hold(|h| *h = FlightHold { controller: 0, pose_actor: 0, yaw: 0.0 });
        fake::map(MEM, 0x2000);
        fake::map(STACK, 0x10000);

        let actor = MEM;
        let vtable = MEM + 0x1000;
        let mut p = MEM + 0x400;
        fake::write_u64(actor + crate::layout::actors::COMPONENTS.offset(), p);
        for (i, off) in crate::layout::actors::CONTROLLER_CHAIN.iter().enumerate() {
            let next = MEM + 0x500 + 0x100 * i as u64;
            fake::write_u64(p + off, next);
            p = next;
        }
        let controller = p;
        fake::write_u64(controller, vtable);
        fake::write_u64(vtable + crate::layout::actors::CCT_CHANGE_ROTATION_SLOT, SET_ROT);
        crate::locations::fake::set(Location::actors_setPositionDirect, SET_POS);
        crate::locations::fake::set(Location::actors_cctChangeRotation, SET_ROT);
        fake::add_function(SET_POS, |_| host_sys::call::CallResult::default());
        let got_rot = std::rc::Rc::new(std::cell::RefCell::new(Vec::<[f32; 9]>::new()));
        let rot_log = std::rc::Rc::clone(&got_rot);
        fake::add_function(SET_ROT, move |a| {
            assert_eq!(a[0], controller);
            let bytes = fake::read(a[1], 36);
            let mut m = [0.0f32; 9];
            for (i, v) in m.iter_mut().enumerate() {
                *v = f32::from_le_bytes(bytes[i * 4..i * 4 + 4].try_into().unwrap());
            }
            rot_log.borrow_mut().push(m);
            host_sys::call::CallResult::default()
        });

        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = STACK + 0x8000;
        // Without a facing (or with NaN): position pinned, neither controller nor pose turned.
        assert!(pin_link(&mut GuestCtx::new(&mut raw), actor, [1.0, 2.0, 3.0], [0.0; 3], None));
        assert!(pin_link(&mut GuestCtx::new(&mut raw), actor, [1.0, 2.0, 3.0], [0.0; 3], Some(f32::NAN)));
        assert!(got_rot.borrow().is_empty());
        assert_eq!(hold().pose_actor, 0);

        // With a finite facing (+pi/2): controller turned by its 3x3 and pose armed for flight_pose.
        let yaw = std::f32::consts::FRAC_PI_2;
        assert!(pin_link(&mut GuestCtx::new(&mut raw), actor, [1.0, 2.0, 3.0], [0.0; 3], Some(yaw)));
        assert_eq!(got_rot.borrow().len(), 1);
        let m = got_rot.borrow()[0];
        let want = [0.0f32, 0.0, 1.0, 0.0, 1.0, 0.0, -1.0, 0.0, 0.0];
        for (a, b) in m.iter().zip(want) {
            assert!((a - b).abs() < 1e-6, "got {m:?}, want {want:?}");
        }
        assert_eq!(hold().pose_actor, actor);
        assert_eq!(hold().yaw, yaw);
    }

    #[test]
    fn links_controller_is_the_end_of_his_chain() {
        fake::reset();
        fake::map(MEM, 0x1000);
        let mut p = MEM;
        for (i, off) in layout::CONTROLLER_CHAIN.iter().enumerate() {
            let next = MEM + 0x100 * (i as u64 + 1);
            fake::write_u64(p + off, next);
            p = next;
        }
        assert_eq!(player_controller(MEM), None, "not a controller");
        fake::write_u64(p, layout::CONTROLLER_VTABLE);
        assert_eq!(player_controller(MEM), Some(p));
    }

    /// The Inventory page's song game: one song's learned flag as the game's data holds it (the value in play and the
    /// save's copy after it) and the game's Bool setter, whose change waits for the game's next update.
    struct SongGame {
        item: usize,
        entry: u64,
        queued: std::rc::Rc<Cell<Option<bool>>>,
    }

    impl SongGame {
        const VALUE: u64 = 0x16;
        const SAVED: u64 = 0x17;

        fn new(name: &str, learned: bool, setter: bool) -> Self {
            const TABLE: u64 = 0x8001_0000;
            const ENTRIES: u64 = 0x8002_0000;
            const HOLDERS: u64 = 0x8003_0000;
            const SETTER: u64 = 0x8004_0000;
            fake::reset();
            crate::locations::fake::reset();
            for at in [MEM, TABLE, ENTRIES, HOLDERS] {
                fake::map(at, 0x2000);
            }
            fake::map(0x8400_0000, 0x1_0000);
            fake::write_u64(HOLDERS, HOLDERS + 0x100);
            fake::write_u64(HOLDERS + 0x100, MEM);
            crate::locations::fake::set(Location::flags_manager, HOLDERS);
            let song = travel::song_flag(name).expect("a song");
            let c = FlagKind::Bool.container();
            assert_eq!(c.value, Self::VALUE);
            fake::write_u32(MEM + c.at + 8, 1);
            fake::write_u64(MEM + c.at + 16, ENTRIES);
            fake::write_u64(MEM + c.at + 24, TABLE);
            fake::write_u32(MEM + c.at + 36, 4);
            fake::write_u32(TABLE + u64::from(song % 4) * 8, song);
            fake::write(ENTRIES + Self::VALUE, &[u8::from(learned), u8::from(learned)]);
            let queued = std::rc::Rc::new(Cell::new(None));
            if setter {
                let set = std::rc::Rc::clone(&queued);
                fake::add_function(SETTER, move |a| {
                    if a[0] == MEM && a[2] == u64::from(song) {
                        set.set(Some(a[1] & 1 != 0));
                    }
                    host_sys::call::CallResult::default()
                });
                crate::locations::fake::set(Location::flags_setBool, SETTER);
            }
            let item = travel::INVENTORY_ITEMS.iter().position(|n| *n == name).expect("on the Inventory page");
            SongGame { item, entry: ENTRIES, queued }
        }

        fn toggle(&self) {
            self.edit(INVENTORY_TOGGLE);
        }

        fn edit(&self, op: u32) {
            let mut raw = guest::Ctx::zeroed();
            raw.x[31] = 0x8400_8000;
            inventory_edit(&mut GuestCtx::new(&mut raw), self.item, op);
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

        /// The song learned: in play, and in the save's copy.
        fn learned(&self) -> (bool, bool) {
            (fake::read(self.entry + Self::VALUE, 1) == [1], fake::read(self.entry + Self::SAVED, 1) == [1])
        }
    }

    #[test]
    fn a_song_edit_reaches_the_saves_copy() {
        for (song, _) in crate::layout::travel::SONG_FLAGS {
            for learned in [false, true] {
                let game = SongGame::new(song, learned, true);
                game.toggle();
                game.update();
                assert_eq!(game.learned(), (!learned, !learned), "{song}: in play, and what a save keeps");
            }
        }
    }

    #[test]
    fn a_songs_unlock_or_relock_asks_for_that_whatever_it_finds() {
        // (the menu's edits: worked out before the game took an earlier one, they never ask the opposite: #2980)
        for (op, learned, after) in [
            (INVENTORY_UNLOCK, false, true),
            (INVENTORY_UNLOCK, true, true),
            (INVENTORY_RELOCK, true, false),
            (INVENTORY_RELOCK, false, false),
        ] {
            let game = SongGame::new("Item_Melody_EponaSong", learned, true);
            game.edit(op);
            game.update();
            assert_eq!(game.learned(), (after, after), "op {op}, learned {learned}");
        }
    }

    #[test]
    fn a_song_edit_the_save_would_not_keep_is_refused() {
        // (a game build without the setter)
        for learned in [false, true] {
            let game = SongGame::new("Item_Melody_SunSong", learned, false);
            game.toggle();
            game.update();
            assert_eq!(game.learned(), (learned, learned));
            assert!(fake::log_lines().iter().any(|(_, l)| l.ends_with("learned flag unavailable")));
        }
    }

    #[test]
    fn the_storys_flags_hold_the_clock_at_one_value_each() {
        assert_eq!(crate::flags::hash(b"HyruleField_ArriveEntrance"), layout::ARRIVAL_FLAG);
        assert_eq!(crate::flags::hash(b"Step_Meet_DekuTree"), layout::DEKU_TREE_STEP);
        assert_eq!(crate::flags::hash(b"Ready"), layout::STEP_READY);
        let ready = Some(i64::from(layout::STEP_READY));
        assert_eq!(clock_locks(ready, |_| Some(false)), [None, None], "at Ready the clock runs, whatever the flags");
        assert_eq!(clock_locks(ready, |_| Some(true)), [None, None]);
        let step = Some(i64::from(crate::flags::hash(b"Step01")));
        assert!(clock_locks(None, |_| Some(false))[0].is_some(), "a step not read is not Ready");
        let held = |arrived: Option<bool>, night: Option<bool>| {
            clock_locks(step, |f| if f == layout::ARRIVAL_FLAG { arrived } else { night })
                .map(|l| l.map(|l| (l.flag, l.free)))
        };
        let (arrival, first_night) =
            (Some((layout::ARRIVAL_FLAG, true)), Some((crate::travel::FIRST_NIGHT_FLAG, false)));
        assert_eq!(held(Some(false), Some(false)), [arrival, None], "before Hyrule Field");
        assert_eq!(held(Some(true), Some(true)), [None, first_night], "the first adult night");
        assert_eq!(held(Some(true), Some(false)), [None, None], "the clock runs");
        assert_eq!(held(None, None), [None, None], "not read: nothing to let go");
    }

    const ARRIVAL: &[u8] = b"HyruleField_ArriveEntrance";
    const NIGHT: &[u8] = b"HrlField_HasEnteredFirstTime_Adult";
    /// One at a time: the tests that give the menu's action (it is the process's).
    static ACTION_TESTS: Mutex<()> = Mutex::new(());
    /// Link's actor in the clock's tests.
    const LINK: u64 = 0x8002_0000;

    /// A game whose clock can be set and whose story's flags are `arrived` and `night`: the flags set through the
    /// game's setter and the seconds its clock was set to, in order.
    #[allow(clippy::type_complexity, reason = "a test's two records")]
    fn clock_game(
        arrived: bool,
        night: bool,
    ) -> (std::rc::Rc<std::cell::RefCell<Vec<(u64, u64)>>>, std::rc::Rc<std::cell::RefCell<Vec<u64>>>) {
        const FLAGS: u64 = 0x8000_0000;
        const WORLD: u64 = 0x8001_0000;
        const SETTER: u64 = 0x8004_0000;
        fake::reset();
        crate::locations::fake::reset();
        crate::flags::fake_bools(FLAGS, &[(crate::flags::hash(ARRIVAL), arrived), (crate::flags::hash(NIGHT), night)]);
        fake::map(WORLD, 0x2000);
        fake::write_u64(WORLD, WORLD + 0x10);
        fake::write_u64(WORLD + 0x10, WORLD + 0x100);
        fake::write_u64(WORLD + 0x100 + layout::WORLD_CLOCK.offset(), WORLD + 0x1000);
        crate::locations::fake::set(Location::state_world, WORLD);
        let (flags, times) = (std::rc::Rc::default(), std::rc::Rc::default());
        let set: std::rc::Rc<std::cell::RefCell<Vec<(u64, u64)>>> = std::rc::Rc::clone(&flags);
        fake::add_function(SETTER, move |a| {
            set.borrow_mut().push((a[2], a[1]));
            host_sys::call::CallResult::default()
        });
        crate::locations::fake::set(Location::flags_setBool, SETTER);
        let set: std::rc::Rc<std::cell::RefCell<Vec<u64>>> = std::rc::Rc::clone(&times);
        fake::add_function(layout::SET_TIME.0, move |a| {
            set.borrow_mut().push(a[1]);
            host_sys::call::CallResult::default()
        });
        (flags, times)
    }

    /// The game's update of its data: each flag its setter was given holds its value.
    fn flags_made(flags: &[(u64, u64)]) {
        const FLAGS: u64 = 0x8000_0000;
        let c = FlagKind::Bool.container();
        for &(flag, value) in flags {
            let i = u64::from(flag != u64::from(crate::flags::hash(ARRIVAL)));
            fake::write(FLAGS + 0x2000 + i * c.stride + c.value, &[u8::from(value != 0)]);
        }
    }

    /// The bug: Time of day's action, as the menu gives it, while the story holds the clock. The game drops a time asked
    /// for while the lock's flag holds, so the action must ask only once the flag has changed.
    #[test]
    fn time_of_day_reaches_a_clock_the_story_holds() {
        let _alone = lock(&ACTION_TESTS);
        for (arrived, night) in [(false, false), (true, true)] {
            let (flags, times) = clock_game(arrived, night);
            fake::set_now(1);
            let mut raw = guest::Ctx::zeroed();
            let mut g = GuestCtx::new(&mut raw);
            let mut tools = Tools::new();
            give_action(Action::SetHour(18).code());
            tools.update(&mut g, LINK, 0);
            assert!(times.borrow().is_empty(), "asked for while the story holds the clock: the game drops it");
            flags_made(&flags.borrow());
            tools.update(&mut g, LINK, 0);
            tools.update(&mut g, LINK, 0);
            assert_eq!(*times.borrow(), [18 * 3600]);
        }
    }

    /// A waiting hour of 18:00 whose lock is let go, after `between`: the times the clock was set to.
    fn waited_through(link: u64, between: impl Fn()) -> Vec<u64> {
        let (flags, times) = clock_game(false, false);
        fake::set_now(1);
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        let mut tools = Tools::new();
        tools.ask_hour(&mut g, 18);
        flags_made(&flags.borrow());
        between();
        tools.update(&mut g, link, 0);
        tools.update(&mut g, link, 0);
        times.take()
    }

    #[test]
    fn a_waiting_hour_is_its_saves_alone() {
        let _alone = lock(&ACTION_TESTS);
        // (the same save: a frame of 300 ms or 3 s, or another map's Link, keeps it: its flag has changed already)
        assert_eq!(waited_through(LINK, || fake::advance(300_000_000)), [18 * 3600]);
        assert_eq!(waited_through(LINK, || fake::advance(3_000_000_000)), [18 * 3600]);
        assert_eq!(waited_through(LINK + 0x1000, || ()), [18 * 3600]);
        // (another save read, however fast it loads; back at the title, or the tools off)
        assert!(waited_through(LINK, save_read).is_empty());
        assert!(waited_through(LINK, clear_queued_actions).is_empty());
    }

    #[test]
    fn a_flag_not_read_is_not_let_go() {
        let (_, times) = clock_game(false, false);
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        let mut tools = Tools::new();
        tools.ask_hour(&mut g, 18);
        crate::locations::fake::set(Location::flags_manager, 0);
        tools.hour_step(&mut g);
        assert!(tools.hour.is_some() && times.borrow().is_empty());
    }

    #[test]
    fn the_saves_flags_are_left_alone_with_no_clock_to_set() {
        let (flags, times) = clock_game(false, false);
        crate::locations::fake::set(Location::state_world, 0);
        let mut raw = guest::Ctx::zeroed();
        let mut tools = Tools::new();
        tools.ask_hour(&mut GuestCtx::new(&mut raw), 18);
        assert!(flags.borrow().is_empty() && times.borrow().is_empty() && tools.hour.is_none());
    }

    #[test]
    fn an_hour_is_set_at_once_when_nothing_holds_the_clock() {
        let (flags, times) = clock_game(true, false);
        let mut raw = guest::Ctx::zeroed();
        let mut tools = Tools::new();
        tools.ask_hour(&mut GuestCtx::new(&mut raw), 18);
        assert_eq!(*times.borrow(), [18 * 3600]);
        assert!(flags.borrow().is_empty() && tools.hour.is_none(), "no flag of the story's is touched");
    }

    #[test]
    fn an_hour_asked_for_while_the_story_holds_the_clock_waits_for_the_lock() {
        for (arrived, night, set) in [
            (false, false, (u64::from(layout::ARRIVAL_FLAG), 1)),
            (true, true, (u64::from(crate::travel::FIRST_NIGHT_FLAG), 0)),
        ] {
            let (flags, times) = clock_game(arrived, night);
            let mut raw = guest::Ctx::zeroed();
            let mut g = GuestCtx::new(&mut raw);
            let mut tools = Tools::new();
            tools.ask_hour(&mut g, 18);
            assert_eq!(*flags.borrow(), [set], "the lock's flag, through the game's setter");
            tools.hour_step(&mut g);
            assert!(times.borrow().is_empty(), "the game would drop it: the flag has not changed yet");
            flags_made(&flags.borrow());
            tools.hour_step(&mut g);
            tools.hour_step(&mut g);
            assert_eq!(*times.borrow(), [18 * 3600], "set once, when the clock is let go");
        }
    }

    #[test]
    fn the_last_hour_asked_for_is_the_one_set() {
        let (flags, times) = clock_game(false, false);
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        let mut tools = Tools::new();
        tools.ask_hour(&mut g, 18);
        flags_made(&flags.borrow());
        // (the lock let go before the first was set: the second is set at once, and the first never over it)
        tools.ask_hour(&mut g, 7);
        tools.hour_step(&mut g);
        assert_eq!(*times.borrow(), [7 * 3600]);
    }

    #[test]
    fn an_hour_is_given_up_when_the_lock_never_lets_go() {
        let (_, times) = clock_game(false, false);
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        let mut tools = Tools::new();
        tools.ask_hour(&mut g, 18);
        for _ in 0..HOUR_WAIT {
            tools.hour_step(&mut g);
        }
        assert!(tools.hour.is_none() && times.borrow().is_empty());
    }

    struct RupeeGame {
        item: usize,
        queued_delta: std::rc::Rc<Cell<Option<i32>>>,
    }

    const WALLET_UNAVAILABLE: &str =
        "cheats: rupees: the wallet's size isn't set yet (PlayerStatus.MaxRupee), edit refused";

    impl RupeeGame {
        fn new(rupees: i32, wallet_cap: Option<i32>, has_adder: bool) -> Self {
            const MEM: u64 = 0x8000_0000;
            const TABLE: u64 = 0x8001_0000;
            const ENTRIES: u64 = 0x8002_0000;
            const HOLDERS: u64 = 0x8003_0000;
            const ADDER: u64 = 0x8004_0000;
            fake::reset();
            crate::locations::fake::reset();
            for at in [MEM, TABLE, ENTRIES, HOLDERS] {
                fake::map(at, 0x2000);
            }
            fake::map(0x8400_0000, 0x1_0000);
            fake::write_u64(HOLDERS, HOLDERS + 0x100);
            fake::write_u64(HOLDERS + 0x100, MEM);
            crate::locations::fake::set(Location::flags_manager, HOLDERS);

            let hash = crate::layout::player::FLAG_RUPEES;
            let c = FlagKind::Int.container();
            fake::write_u32(MEM + c.at + 8, if wallet_cap.is_some() { 2 } else { 1 });
            fake::write_u64(MEM + c.at + 16, ENTRIES);
            fake::write_u64(MEM + c.at + 24, TABLE);
            fake::write_u32(MEM + c.at + 36, 4);
            let rupees_slot = hash % 4;
            fake::write_u32(TABLE + u64::from(rupees_slot) * 8, hash);
            fake::write_u32(ENTRIES + c.value, rupees.cast_unsigned());
            if let Some(cap) = wallet_cap {
                // The wallet's size as the game sets it (`PlayerStatus.MaxRupee`, #3475), entry 1: its slot follows
                // the rupees' when the two hashes land on the same one.
                let cap_hash = crate::layout::player::FLAG_MAX_RUPEES;
                let start = cap_hash % 4;
                let cap_slot = if start == rupees_slot { (start + 1) % 4 } else { start };
                fake::write_u32(TABLE + u64::from(cap_slot) * 8, cap_hash);
                fake::write_u32(TABLE + u64::from(cap_slot) * 8 + 4, 1);
                fake::write_u32(ENTRIES + c.stride + c.value, cap.cast_unsigned());
            }

            let queued_delta = std::rc::Rc::new(Cell::new(None));
            if has_adder {
                let q = std::rc::Rc::clone(&queued_delta);
                fake::add_function(ADDER, move |a| {
                    if a[0] == MEM && a[2] == u64::from(hash) {
                        q.set(Some(a[1] as u32 as i32));
                    }
                    host_sys::call::CallResult::default()
                });
                crate::locations::fake::set(Location::flags_addInt, ADDER);
            }
            let item = travel::INVENTORY_ITEMS
                .iter()
                .position(|n| *n == travel::RUPEE_ITEM)
                .expect("Rupees on the Inventory page");
            RupeeGame { item, queued_delta }
        }

        fn edit(&self, delta: i32) {
            let mut raw = guest::Ctx::zeroed();
            raw.x[31] = 0x8400_8000;
            inventory_edit(&mut GuestCtx::new(&mut raw), self.item, (64 + delta) as u32);
        }
    }

    #[test]
    fn rupee_edits_respect_wallet_caps_and_refuse_failed_lookups() {
        // The wallet's size flag being absent must return None and refuse the edit without calling flags.addInt.
        let missing = RupeeGame::new(350, None, true);
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8400_8000;
        assert_eq!(travel::rupee_cap(), None);
        assert_eq!(travel::item_count(&mut GuestCtx::new(&mut raw), travel::RUPEE_ITEM), None);
        missing.edit(10);
        assert_eq!(missing.queued_delta.get(), None);
        assert!(fake::log_lines().iter().any(|(_, line)| line == WALLET_UNAVAILABLE));

        // Wallet caps as the game sets them (the old release's 99 / 200 / 500), clamped to [0, cap].
        for (cap, start, delta, expected) in [
            (99, 80, 50, Some(19)),    // 80 + 50 -> clamped to 99 (+19)
            (200, 180, 50, Some(20)),  // 180 + 50 -> clamped to 200 (+20)
            (500, 480, 50, Some(20)),  // 480 + 50 -> clamped to 500 (+20)
            (500, 10, -50, Some(-10)), // 10 - 50 -> clamped to 0 (-10)
        ] {
            let g = RupeeGame::new(start, Some(cap), true);
            g.edit(delta);
            assert_eq!(g.queued_delta.get(), expected);
        }
    }

    #[test]
    fn rupee_edits_reach_the_wallet_the_game_gives() {
        // The Switch 2 release's Giant's Wallet holds 1000 (#3475: the HUD reads 1000/1000 and the item's own text
        // says so), where the N64 and 3DS releases' table said 500; the game's own `PlayerStatus.MaxRupee` flag is
        // the wallet's size, set when the game gives the wallet. 980 + 50 reaches 1000 (+20), not the old 500 (-480).
        for (wallet, cap, start, delta, expected) in [
            ("Giant's", 1000, 980, 50, Some(20)),
            ("Adult's", 500, 480, 50, Some(20)),
            ("starting", 200, 180, 50, Some(20)),
        ] {
            let g = RupeeGame::new(start, Some(cap), true);
            g.edit(delta);
            assert_eq!(g.queued_delta.get(), expected, "{wallet} wallet: cap {cap}");
        }

        // The wallet's size not set (0, as before the game gives one) or unreadable: refuse rather than guess a cap.
        for cap in [None, Some(0)] {
            let g = RupeeGame::new(100, cap, true);
            g.edit(50);
            assert_eq!(g.queued_delta.get(), None, "cap {cap:?}: the edit is refused");
            assert!(fake::log_lines().iter().any(|(_, line)| line == WALLET_UNAVAILABLE), "cap {cap:?}");
        }
    }
}
