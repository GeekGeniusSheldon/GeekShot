//! Link, read-only: whether he is in play, where he stands and moves, which way he faces, his life, rupees, tokens and
//! pieces of heart. The control bridge's samples and the mods' `player.state()` read here.
//!
//! Made for the acquire phase as [`crate::state`] is: bounded guest reads, no lock, no allocation, no call into the
//! game, any thread. Link's actor is the one his last update handed over ([`seen`], from his update's site, on
//! whichever job worker updates him); it is used only when that update was within [`crate::state::PLAYER_PRESENT_NS`]
//! and the actor still is Link (his vtable, and his components' movement pointing back at him), so an actor a
//! background thread deleted since reads as Link absent, not as another object's floats.
//!
//! What may be mid-update: the job worker that updates Link is not proven joined at the phase, and the background
//! threads run through it. Each field is read whole and checked: the position's three floats are copied at once and
//! must be finite and within 1e6 m (a torn or freed actor's floats are not), the flags are read as [`crate::flags`]
//! reads them. A position can still be one frame's x with the next frame's z if Link's update overlaps the read;
//! nothing here tells that apart. A field that cannot be read is `None`, never a guess.

use core::sync::atomic::{AtomicI32, AtomicI64, AtomicU32, AtomicU64, Ordering, fence};

use crate::flags::{FlagKind, GameData};
use crate::layout::player as layout;
use crate::locations::Location;
use crate::mem;
use crate::state::PLAYER_PRESENT_NS;

/// The fields this service reads, as bits of [`features`].
pub mod field {
    /// Whether Link is in play.
    pub const PRESENT: u32 = 1 << 0;
    /// His position.
    pub const POS: u32 = 1 << 1;
    /// His character controller's body's linear velocity.
    pub const VEL: u32 = 1 << 2;
    /// His life.
    pub const LIFE: u32 = 1 << 3;
    /// His most life.
    pub const MAX_LIFE: u32 = 1 << 4;
    /// His rupees.
    pub const RUPEES: u32 = 1 << 5;
    /// The wallet's size.
    pub const WALLET: u32 = 1 << 6;
    /// His facing.
    pub const FACING: u32 = 1 << 7;
    /// His Gold Skulltula tokens.
    pub const TOKENS: u32 = 1 << 8;
    /// The pieces of heart he found in all.
    pub const PIECES: u32 = 1 << 9;
    /// The highest y he reached since he last stood on the ground.
    pub const AIR_PEAK: u32 = 1 << 10;
    /// All of them.
    pub const ALL: u32 = (1 << 11) - 1;
}

/// The fields this build can provide, as [`field`] bits (`game_player_features`): every one, on this game; his air
/// peak where the build names the life components' class, which tells his life component.
#[must_use]
pub fn features() -> u32 {
    if Location::rules_lifeVtable.addr() == 0 { field::ALL & !field::AIR_PEAK } else { field::ALL }
}

/// Link now, as [`read`] reads him. A field that was not read is `None`.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Player {
    /// Link is in play: updated within [`PLAYER_PRESENT_NS`], and his actor still his.
    pub present: bool,
    /// His position: metres, the game's axes (only while present).
    pub pos: Option<[f32; 3]>,
    /// His character controller's body's velocity, metres a second (only while present).
    pub vel: Option<[f32; 3]>,
    /// His life, quarter hearts.
    pub life: Option<i64>,
    /// His most life, quarter hearts.
    pub max_life: Option<i64>,
    /// His rupees.
    pub rupees: Option<i64>,
    /// How many rupees his wallet holds (`None` while the game has not set it: 0).
    pub wallet: Option<i64>,
    /// His facing, degrees in [-180, 180): 0 toward +z, 90 toward +x.
    pub facing: Option<f64>,
    /// His Gold Skulltula tokens (the pouch's count, every 2 s: [`progress`]).
    pub tokens: Option<i64>,
    /// The pieces of heart he found in all (likewise).
    pub pieces: Option<i64>,
    /// The highest y he reached since he last stood on the ground, metres (his y while he stands): where the game
    /// measures a fall from (only while present).
    pub air_peak: Option<f32>,
}

/// The last update's actor and when it was (both written by it, read by anyone: each whole).
static ACTOR: AtomicU64 = AtomicU64::new(0);
static SEEN_NS: AtomicI64 = AtomicI64::new(0);
/// [`progress`]'s counts, -1 until counted.
static TOKENS: AtomicI32 = AtomicI32::new(-1);
static PIECES: AtomicI32 = AtomicI32::new(-1);

/// His Gold Skulltula tokens and the pieces of heart he found, `None` each not known (`game_player_progress`):
/// counted on the game's thread every 2 s (a call into the game, the pouch's count, which no acquire-phase read may
/// make), kept here for [`read`] (any thread).
pub fn progress(tokens: Option<u32>, pieces: Option<u32>) {
    let v = |n: Option<u32>| n.map_or(-1, |n| i32::try_from(n).unwrap_or(i32::MAX));
    TOKENS.store(v(tokens), Ordering::Relaxed);
    PIECES.store(v(pieces), Ordering::Relaxed);
}

/// Link's update, after its checks (`game_player_seen`): his actor, his air peak as his own thread has it, and now.
pub fn seen(actor: u64) {
    ACTOR.store(actor, Ordering::Relaxed);
    sample_air_peak(actor);
    SEEN_NS.store(host_sys::time::now_ns(), Ordering::Release);
}

/// His air peak as his last update's site sampled it, with the actor it is his for: written by [`sample_air_peak`]
/// alone (his update's site, on the one thread updating him), read by anyone as a pair (`seq` odd while it is
/// written). `peak` is the float's bits, with bit 32 set when it was read.
struct PeakSample {
    seq: AtomicU32,
    actor: AtomicU64,
    peak: AtomicU64,
}

impl PeakSample {
    const fn new() -> Self {
        Self { seq: AtomicU32::new(0), actor: AtomicU64::new(0), peak: AtomicU64::new(0) }
    }
}

#[cfg(not(any(test, feature = "fake")))]
static PEAK_SAMPLE: PeakSample = PeakSample::new();

// (a fake game's memory is its thread's, and so is its sample: the tests run fake games side by side)
#[cfg(any(test, feature = "fake"))]
std::thread_local! {
    static PEAK_SAMPLE: PeakSample = const { PeakSample::new() };
}

fn with_sample<R>(f: impl FnOnce(&PeakSample) -> R) -> R {
    #[cfg(not(any(test, feature = "fake")))]
    {
        f(&PEAK_SAMPLE)
    }
    #[cfg(any(test, feature = "fake"))]
    {
        PEAK_SAMPLE.with(f)
    }
}

/// His air peak sampled on his own thread, at his update's site (`player.update`, in his movement update): the life
/// component's update that keeps it runs on that thread in his frame, so the value is one a whole update left, never
/// half of a store in progress. Published with `actor` as one pair for [`air_peak`].
fn sample_air_peak(actor: u64) {
    let v = air_peak_now(actor).map_or(0, |y| (1 << 32) | u64::from(y.to_bits()));
    with_sample(|p| {
        let s = p.seq.load(Ordering::Relaxed);
        p.seq.store(s.wrapping_add(1), Ordering::Relaxed);
        fence(Ordering::Release);
        p.actor.store(actor, Ordering::Relaxed);
        p.peak.store(v, Ordering::Relaxed);
        p.seq.store(s.wrapping_add(2), Ordering::Release);
    });
}

/// When Link's update last ran, the host's clock in ns (`game_player_seen_ns`): `None` never.
#[must_use]
pub fn seen_ns() -> Option<i64> {
    Some(SEEN_NS.load(Ordering::Acquire)).filter(|&t| t != 0)
}

/// A pointer field to follow: read whole, 8-aligned, not 0 (a torn record's is anything).
fn ptr_at(base: u64, f: mem::Field<u64>) -> Option<u64> {
    f.read_ptr(base).filter(|p| p & 7 == 0)
}

/// Three floats at `base + off`, when each is finite and within `limit`.
fn floats_at(base: u64, off: u64, limit: f32) -> Option<[f32; 3]> {
    let mut b = [0u8; 12];
    if !mem::read_bytes(base, off, &mut b) {
        return None;
    }
    let v: [f32; 3] =
        core::array::from_fn(|i| f32::from_le_bytes([b[4 * i], b[4 * i + 1], b[4 * i + 2], b[4 * i + 3]]));
    v.iter().all(|x| x.is_finite() && x.abs() <= limit).then_some(v)
}

/// His controller's body's linear velocity, for host code that has Link's actor in hand (`game_player_vel`): finite,
/// within 1e4 m/s, `None` when not read.
#[must_use]
pub fn vel(actor: u64) -> Option<[f32; 3]> {
    let mut p = ptr_at(actor, layout::COMPONENTS)?;
    for f in layout::CCT_CHAIN {
        p = ptr_at(p, f)?;
    }
    // (a character controller: its class's ChangePosition is the game's)
    let vtable = ptr_at(p, layout::CCT_VTABLE)?;
    let method = layout::CCT_METHOD.read(vtable)?;
    let expected = Location::actors_cctChangePosition.addr();
    if expected == 0 || method != expected {
        return None;
    }
    let body = ptr_at(p, layout::CCT_BODY)?;
    floats_at(body, layout::BODY_VELOCITY_AT, 1e4)
}

/// His position, for host code that has Link's actor in hand (`game_player_pos`): finite, within 1e6 m, `None` when
/// not read.
#[must_use]
pub fn pos(actor: u64) -> Option<[f32; 3]> {
    if actor == 0 {
        return None;
    }
    floats_at(actor, layout::POS_AT, 1e6)
}

/// His life component, where his air peak is kept: the life components' class, and its internal damage calculator's
/// actor him (`None` for another actor, a freed one, or a build whose class is not named).
fn air_peak_home(actor: u64) -> Option<u64> {
    let components = ptr_at(actor, layout::COMPONENTS)?;
    let life = ptr_at(components, layout::COMPONENTS_LIFE)?;
    let class = Location::rules_lifeVtable.addr();
    (class != 0 && layout::ACTOR_VTABLE.read(life) == Some(class) && layout::AIR_PEAK_ACTOR.read(life) == Some(actor))
        .then_some(life)
}

/// The life component's air peak now, on the thread updating him: finite, within 1e6 m.
fn air_peak_now(actor: u64) -> Option<f32> {
    let life = air_peak_home(actor)?;
    layout::AIR_PEAK_Y.read(life).filter(|y| y.is_finite() && y.abs() <= 1e6)
}

/// The highest y he reached since he last stood on the ground, metres, for host code that has Link's actor in hand
/// (`game_player_air_peak`): his y while he stands; finite, within 1e6 m. As his last update's site sampled it on his
/// own thread ([`seen`]), for `actor` only: `None` when it was not read there, was sampled for another actor, or a
/// sample was being written through every look. No guest memory is read here.
#[must_use]
pub fn air_peak(actor: u64) -> Option<f32> {
    with_sample(|p| {
        for _ in 0..4 {
            let s = p.seq.load(Ordering::Acquire);
            if s & 1 == 1 {
                core::hint::spin_loop();
                continue;
            }
            let (a, v) = (p.actor.load(Ordering::Relaxed), p.peak.load(Ordering::Relaxed));
            fence(Ordering::Acquire);
            if p.seq.load(Ordering::Relaxed) == s {
                let bits = u32::try_from(v & 0xffff_ffff).unwrap_or(0);
                return (actor != 0 && a == actor && v >> 32 == 1).then(|| f32::from_bits(bits));
            }
        }
        None
    })
}

/// His player object, where the point his fall is measured from is kept: its actor him (`None` for another actor's or a
/// freed one).
fn fall_start_home(actor: u64) -> Option<u64> {
    let components = ptr_at(actor, layout::COMPONENTS)?;
    let player = ptr_at(components, layout::COMPONENTS_PLAYER)?;
    (layout::PLAYER_ACTOR.read(player) == Some(actor)).then_some(player)
}

/// Link's air peak set to his y now (`game_player_reset_air_peak`): a jump after it peaks from here, and a fall is
/// measured from here, as from where he last stood. Three floats: his life component's air peak and his player
/// object's fall start (the y of its point, and its copy), from which the game makes the air peak again each frame.
/// False, nothing written, when `actor` is not Link's (his life component's calculator or his player object not him)
/// or his y cannot be read, or any of the three may not be written (all three are checked before the first is). For the
/// site `actors.write`, on his own thread before his update reads them (`crate::actors` writes,
/// [`crate::actors::WriteKinds::AIR_PEAK`]): a store from another thread is undone by an update in progress.
#[must_use]
pub fn reset_air_peak_of(actor: u64) -> bool {
    let (Some(p), Some(life), Some(player)) = (pos(actor), air_peak_home(actor), fall_start_home(actor)) else {
        return false;
    };
    let size = core::mem::size_of::<f32>() as u64;
    let writable = [(player, layout::FALL_START_Y), (player, layout::FALL_START_Y2), (life, layout::AIR_PEAK_Y)]
        .iter()
        .all(|&(base, f)| mem::at(base, f.offset(), size).is_some());
    if !writable {
        return false;
    }
    let y = p[1];
    layout::FALL_START_Y.write(player, y) && layout::FALL_START_Y2.write(player, y) && layout::AIR_PEAK_Y.write(life, y)
}

/// His facing from the map's flag, degrees in [-180, 180): 0 toward +z, 90 toward +x (`game_player_facing`).
#[must_use]
pub fn facing(mgr: GameData) -> Option<f64> {
    mgr.float(layout::FLAG_PLAYER_ROT).map(facing_of)
}

/// The map's rotation as Link's facing: the map's points the other way, so + 180, in [-180, 180).
fn facing_of(rot: f32) -> f64 {
    let d = (f64::from(rot) + 360.0) % 360.0;
    (if d < 0.0 { d + 360.0 } else { d }) - 180.0
}

/// An Int flag of his (`layout::player::FLAG_LIFE`, `FLAG_MAX_LIFE`, `FLAG_RUPEES`, `FLAG_MAX_RUPEES`), `None` when
/// not read (`game_player_number`).
#[must_use]
pub fn number(mgr: GameData, flag: u32) -> Option<i64> {
    mgr.number(FlagKind::Int, flag)
}

/// Whether `actor` is Link's actor: his vtable, and his movement pointing back at him.
fn is_link(actor: u64) -> bool {
    let vtable = Location::actors_vtable.addr();
    if vtable == 0 || layout::ACTOR_VTABLE.read(actor) != Some(vtable) {
        return false;
    }
    let Some(components) = layout::COMPONENTS.read(actor) else { return false };
    let Some(movement) = layout::COMPONENTS_MOVEMENT.read(components) else { return false };
    layout::MOVEMENT_ACTOR.read(movement) == Some(actor)
}

/// The last updated actor while it still is Link and was updated within [`PLAYER_PRESENT_NS`].
fn now_actor() -> Option<u64> {
    let seen = seen_ns()?;
    let actor = ACTOR.load(Ordering::Relaxed);
    (host_sys::time::now_ns() - seen < PLAYER_PRESENT_NS && is_link(actor)).then_some(actor)
}

/// Link's actor while he is present, as [`read`] tells it (`game_player_actor`), `None` when he is not: for code that
/// queues a write to him. Bounded reads, any thread.
#[must_use]
pub fn actor() -> Option<u64> {
    now_actor()
}

/// Link now (`game_player_read`). When he is not present, the position and velocity are not read; life, rupees and
/// facing are read from the game's flags whenever they exist (they hold the save's values in menus and loads too).
#[must_use]
pub fn read() -> Player {
    let actor = now_actor();
    let mut p = Player { present: actor.is_some(), ..Player::default() };
    if let Some(a) = actor {
        p.pos = pos(a);
        p.vel = vel(a);
        p.air_peak = air_peak(a);
    }
    if let Some(mgr) = GameData::current() {
        p.facing = facing(mgr);
        p.life = number(mgr, layout::FLAG_LIFE);
        p.max_life = number(mgr, layout::FLAG_MAX_LIFE);
        p.rupees = number(mgr, layout::FLAG_RUPEES);
        // (0 before the game sets it: not read)
        p.wallet = number(mgr, layout::FLAG_MAX_RUPEES).filter(|&w| w > 0);
    }
    let known = |n: i32| (n >= 0).then_some(i64::from(n));
    p.tokens = known(TOKENS.load(Ordering::Relaxed));
    p.pieces = known(PIECES.load(Ordering::Relaxed));
    p
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::locations::fake as locations;
    use host_sys::fake;

    const LINK: u64 = 0x8000_0000;
    const COMPONENTS: u64 = 0x8001_0000;
    const MOVEMENT: u64 = 0x8002_0000;
    const VTABLE: u64 = 0x8003_0000;

    fn link() {
        fake::reset();
        locations::reset();
        for a in [LINK, COMPONENTS, MOVEMENT, VTABLE] {
            fake::map(a, 0x1000);
        }
        locations::set(Location::actors_vtable, VTABLE);
        fake::write_u64(LINK, VTABLE);
        fake::write_u64(LINK + 624, COMPONENTS);
        fake::write_u64(COMPONENTS + 800, MOVEMENT);
        fake::write_u64(MOVEMENT + 24, LINK);
    }

    fn put_floats(at: u64, v: [f32; 3]) {
        for (i, f) in v.iter().enumerate() {
            fake::write_u32(at + 4 * i as u64, f.to_bits());
        }
    }

    #[test]
    fn link_is_his_vtable_and_his_movement_pointing_back() {
        link();
        assert!(is_link(LINK));
        fake::write_u64(MOVEMENT + 24, LINK + 8);
        assert!(!is_link(LINK), "a movement that is another's");
        link();
        fake::write_u64(LINK, VTABLE + 8);
        assert!(!is_link(LINK), "another class");
        link();
        locations::reset();
        assert!(!is_link(LINK), "a build that names no vtable has no Link to tell");
    }

    #[test]
    fn a_position_must_be_finite_and_near() {
        link();
        put_floats(LINK + 0x31c, [1.0, 2.0, -3.0]);
        assert_eq!(pos(LINK), Some([1.0, 2.0, -3.0]));
        put_floats(LINK + 0x31c, [1.0, f32::NAN, 0.0]);
        assert_eq!(pos(LINK), None);
        put_floats(LINK + 0x31c, [2e6, 0.0, 0.0]);
        assert_eq!(pos(LINK), None);
        assert_eq!(pos(0), None);
    }

    #[test]
    fn the_velocity_is_the_controllers_bodys() {
        const CHAIN: u64 = 0x8010_0000;
        const CCT_VTABLE: u64 = 0x8011_0000;
        const BODY: u64 = 0x8012_0000;
        link();
        fake::map(CHAIN, 0x1000);
        fake::map(CCT_VTABLE, 0x1000);
        fake::map(BODY, 0x1000);
        // (components +0x50 -> a +0x20 -> b +0x10 -> c +0x08 -> the controller, all in CHAIN)
        fake::write_u64(COMPONENTS + 0x50, CHAIN);
        fake::write_u64(CHAIN + 0x20, CHAIN + 0x100);
        fake::write_u64(CHAIN + 0x110, CHAIN + 0x200);
        fake::write_u64(CHAIN + 0x208, CHAIN + 0x300);
        let cct = CHAIN + 0x300;
        fake::write_u64(cct, CCT_VTABLE);
        fake::write_u64(CCT_VTABLE + 0xe8, 0x8100_0000);
        fake::write_u64(cct + 0x20, BODY);
        put_floats(BODY + 0xe0, [0.5, -1.0, 2.0]);
        assert_eq!(vel(LINK), None, "the build names no ChangePosition");
        locations::set(Location::actors_cctChangePosition, 0x8100_0000);
        assert_eq!(vel(LINK), Some([0.5, -1.0, 2.0]));
        put_floats(BODY + 0xe0, [2e4, 0.0, 0.0]);
        assert_eq!(vel(LINK), None, "faster than anything moves");
    }

    #[test]
    fn the_air_peak_is_his_life_components_and_a_reset_puts_his_y_there() {
        const LIFE: u64 = 0x8020_0000;
        const LIFE_CLASS: u64 = 0x8030_0000;
        const PLAYER: u64 = 0x8040_0000;
        link();
        fake::map(LIFE, 0x2000);
        fake::map(PLAYER, 0x2000);
        fake::write_u64(COMPONENTS + 0x358, PLAYER);
        fake::write_u64(PLAYER + 24, LINK);
        fake::write_u32(PLAYER + 0x18d4, 7.5f32.to_bits());
        fake::write_u32(PLAYER + 0x18ec, 7.5f32.to_bits());
        fake::write_u64(COMPONENTS + 0x2b8, LIFE);
        fake::write_u64(LIFE, LIFE_CLASS);
        fake::write_u64(LIFE + 0x1340, LINK);
        fake::write_u32(LIFE + 0x1898, 7.5f32.to_bits());
        put_floats(LINK + 0x31c, [1.0, 2.25, -3.0]);
        // (read as his update's site sampled it, on his thread: nothing before it, and only for him)
        let sampled = || {
            seen(LINK);
            air_peak(LINK)
        };
        assert_eq!(sampled(), None, "a build that names no life component class");
        locations::set(Location::rules_lifeVtable, LIFE_CLASS);
        assert_eq!(air_peak(LINK), None, "not sampled since");
        assert_eq!(sampled(), Some(7.5));
        fake::write_u32(LIFE + 0x1898, 8.0f32.to_bits());
        assert_eq!(air_peak(LINK), Some(7.5), "no guest read: the sample until his next update");
        assert_eq!(air_peak(LINK + 8), None, "the sample is his alone");
        assert_eq!(sampled(), Some(8.0));
        fake::write_u64(LIFE + 0x1340, LINK + 8);
        assert_eq!(sampled(), None, "a calculator that is another actor's");
        fake::write_u64(LIFE + 0x1340, LINK);
        fake::write_u64(LIFE, LIFE_CLASS + 8);
        assert_eq!(sampled(), None, "not a life component");
        fake::write_u64(LIFE, LIFE_CLASS);
        fake::write_u32(LIFE + 0x1898, f32::INFINITY.to_bits());
        assert_eq!(sampled(), None, "not finite");
        // (the reset: his y now, into the air peak and the player object's fall start; nothing for an actor whose life
        //  component's calculator or player object is not him)
        fake::write_u64(LIFE + 0x1340, LINK + 8);
        assert!(!reset_air_peak_of(LINK), "not his life component");
        fake::write_u64(LIFE + 0x1340, LINK);
        fake::write_u64(PLAYER + 24, LINK + 8);
        assert!(!reset_air_peak_of(LINK), "not his player object");
        assert_eq!(fake::read(LIFE + 0x1898, 4), f32::INFINITY.to_le_bytes(), "nothing written");
        assert_eq!(fake::read(PLAYER + 0x18d4, 4), 7.5f32.to_le_bytes(), "nothing written");
        fake::write_u64(PLAYER + 24, LINK);
        assert!(reset_air_peak_of(LINK));
        assert_eq!(sampled(), Some(2.25), "his y");
        for at in [0x18d4, 0x18ec] {
            assert_eq!(fake::read(PLAYER + at, 4), 2.25f32.to_le_bytes(), "the fall start's {at:#x}");
        }
        fake::set_now(1_000);
        seen(LINK);
        assert_eq!(read().air_peak, Some(2.25), "read() has it");
    }

    /// All three destinations are checked before the first store: a player object whose second copy of the fall start
    /// lies past the memory there leaves every value as it was.
    #[test]
    fn a_reset_writes_nothing_when_a_later_destination_cannot_be_written() {
        const LIFE: u64 = 0x8020_0000;
        const LIFE_CLASS: u64 = 0x8030_0000;
        // (the player object at the end of its mapping: +0x18d4 inside it, +0x18ec past it)
        const PLAYER: u64 = 0x8040_0000;
        link();
        fake::map(LIFE, 0x2000);
        fake::map(PLAYER, 0x18e0);
        locations::set(Location::rules_lifeVtable, LIFE_CLASS);
        fake::write_u64(COMPONENTS + 0x358, PLAYER);
        fake::write_u64(PLAYER + 24, LINK);
        fake::write_u32(PLAYER + 0x18d4, 7.5f32.to_bits());
        fake::write_u64(COMPONENTS + 0x2b8, LIFE);
        fake::write_u64(LIFE, LIFE_CLASS);
        fake::write_u64(LIFE + 0x1340, LINK);
        fake::write_u32(LIFE + 0x1898, 7.5f32.to_bits());
        put_floats(LINK + 0x31c, [1.0, 2.25, -3.0]);
        assert!(!reset_air_peak_of(LINK));
        assert_eq!(fake::read(PLAYER + 0x18d4, 4), 7.5f32.to_le_bytes(), "the first copy untouched");
        assert_eq!(fake::read(LIFE + 0x1898, 4), 7.5f32.to_le_bytes(), "the peak untouched");
    }

    #[test]
    fn the_facing_turns_the_maps_rotation_round() {
        assert_eq!(facing_of(0.0), -180.0);
        assert_eq!(facing_of(180.0), 0.0);
        assert_eq!(facing_of(270.0), 90.0);
        assert_eq!(facing_of(-90.0), 90.0);
        assert_eq!(facing_of(90.0), -90.0);
        for r in [-720.5f32, -181.0, 359.9, 1000.0] {
            let f = facing_of(r);
            assert!((-180.0..180.0).contains(&f), "{r} -> {f}");
        }
    }
}
