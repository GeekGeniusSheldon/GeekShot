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
    /// What he is locked on to ([`super::target`]).
    pub const TARGET: u32 = 1 << 11;
    /// What Navi attends to ([`super::attention`]).
    pub const ATTENTION: u32 = 1 << 12;
    /// All of them.
    pub const ALL: u32 = (1 << 13) - 1;
}

/// The fields this build can provide, as [`field`] bits (`game_player_features`): every one, on this game; his air
/// peak where the build names the life components' class, which tells his life component; what he is locked on to
/// where it names the attention system's variable; what Navi attends to where it names her owner and her class.
#[must_use]
pub fn features() -> u32 {
    let mut f = field::ALL;
    if Location::rules_lifeVtable.addr() == 0 {
        f &= !field::AIR_PEAK;
    }
    if Location::player_attention.addr() == 0 {
        f &= !field::TARGET;
    }
    if Location::player_naviOwner.addr() == 0 || Location::player_naviClass.addr() == 0 {
        f &= !field::ATTENTION;
    }
    f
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
struct LastSeen {
    actor: AtomicU64,
    ns: AtomicI64,
}

impl LastSeen {
    const fn new() -> Self {
        Self { actor: AtomicU64::new(0), ns: AtomicI64::new(0) }
    }
}

#[cfg(not(any(test, feature = "fake")))]
static LAST_SEEN: LastSeen = LastSeen::new();

// (a fake game's memory and clock are its thread's, and so is its Link: the tests run fake games side by side)
#[cfg(any(test, feature = "fake"))]
std::thread_local! {
    static LAST_SEEN: LastSeen = const { LastSeen::new() };
}

fn with_seen<R>(f: impl FnOnce(&LastSeen) -> R) -> R {
    #[cfg(not(any(test, feature = "fake")))]
    {
        f(&LAST_SEEN)
    }
    #[cfg(any(test, feature = "fake"))]
    {
        LAST_SEEN.with(f)
    }
}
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
    with_seen(|l| l.actor.store(actor, Ordering::Relaxed));
    sample_air_peak(actor);
    with_seen(|l| l.ns.store(host_sys::time::now_ns(), Ordering::Release));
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
    Some(with_seen(|l| l.ns.load(Ordering::Acquire))).filter(|&t| t != 0)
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
    floats_at(cct_body(actor)?, layout::BODY_VELOCITY_AT, 1e4)
}

/// His character controller's body (the one [`vel`] reads), `None` when not found.
pub(crate) fn cct_body(actor: u64) -> Option<u64> {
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
    ptr_at(p, layout::CCT_BODY)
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

/// Whether `actor` is Link's actor: his vtable, and his movement pointing back at him, each field read with `read`.
fn is_link_by(actor: u64, read: impl Fn(mem::Field<u64>, u64) -> Option<u64>) -> bool {
    let vtable = Location::actors_vtable.addr();
    if vtable == 0 || read(layout::ACTOR_VTABLE, actor) != Some(vtable) {
        return false;
    }
    let Some(components) = read(layout::COMPONENTS, actor) else { return false };
    let Some(movement) = read(layout::COMPONENTS_MOVEMENT, components) else { return false };
    read(layout::MOVEMENT_ACTOR, movement) == Some(actor)
}

/// The last updated actor while it still is Link and was updated within [`PLAYER_PRESENT_NS`]: bounded reads.
fn now_actor() -> Option<u64> {
    now_actor_by(|f, base| f.read(base))
}

/// [`now_actor`] in copies that never fault (`Field::copy`): for the reads made at any moment, which may meet his
/// records given back by a map change within the presence window ([`target`], [`attention`]); on Windows a plain read
/// of a decommitted page would commit it.
fn now_actor_copied() -> Option<u64> {
    now_actor_by(|f, base| f.copy(base))
}

fn now_actor_by(read: impl Fn(mem::Field<u64>, u64) -> Option<u64>) -> Option<u64> {
    let seen = seen_ns()?;
    let actor = with_seen(|l| l.actor.load(Ordering::Relaxed));
    (host_sys::time::now_ns() - seen < PLAYER_PRESENT_NS && is_link_by(actor, read)).then_some(actor)
}

/// Link's actor while he is present, as [`read`] tells it (`game_player_actor`), `None` when he is not: for code that
/// queues a write to him. Bounded reads, any thread.
#[must_use]
pub fn actor() -> Option<u64> {
    now_actor()
}

/// The actor Link is locked on to now (Z-targeting), `None` when he is locked on to none, is not present, or the
/// build does not name the attention system: the actor the attention system's lock-on link names
/// ([`layout::ATTENTION_LOCK_ON`]), with its serial, as the game's own QueryAttentionSenderGetCheckIsLockedOn tests it
/// (an id, the handle's the same, an actor there not being torn down, the handle again after the serial: [`linked`]).
/// No lock, any thread, every read a copy that never faults, his presence check ([`now_actor_copied`]) included: the
/// system updates on the game's job threads, so it may be a frame late; a link read while it changes has a handle and
/// an id that do not agree, and reads as none.
#[must_use]
pub fn target() -> Option<crate::actors::ActorRef> {
    now_actor_copied()?;
    let var = Location::player_attention.addr();
    if var == 0 {
        return None;
    }
    let system = mem::copy::<u64>(var, 0).filter(|&p| p != 0 && p & 7 == 0)?;
    linked(system.checked_add(layout::ATTENTION_LOCK_ON)?)
}

/// The actor a link the game keeps on its own threads names now, with its serial: [`crate::rules::link_state`]'s test
/// (the serial read while the handle still names the actor, so a handle given to another actor between the reads is
/// none, not the new actor), in copies that never fault (the game may give the records back meanwhile: on Windows a
/// plain read of a decommitted page would commit it).
fn linked(link: u64) -> Option<crate::actors::ActorRef> {
    match crate::rules::link_state(link, crate::rules::Reads::Copied) {
        crate::rules::Linked::Actor { actor, serial } => Some(crate::actors::ActorRef { address: actor, serial }),
        _ => None,
    }
}

/// What Navi attends to now: the actor she flies to, which the target button would lock on to, and its kind.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Attention {
    /// The actor, with its serial.
    pub target: crate::actors::ActorRef,
    /// QueryNaviAttentionType's answer: the kind of what she attends to while she attends (seen: 1 a Kokiri or Saria, 2
    /// a sign), her mode otherwise ([`layout::NAVI_MODE`]).
    pub kind: u32,
}

/// Navi's part, as f_80ccf800 finds it: the owner's parts table's [`layout::NAVI_PART`], of her class.
fn navi() -> Option<u64> {
    let var = Location::player_naviOwner.addr();
    let class = Location::player_naviClass.addr();
    if var == 0 || class == 0 {
        return None;
    }
    // (each pointer followed in a copy that never faults: the game may give the records back meanwhile)
    let ptr = |base: u64, off: u64| mem::copy::<u64>(base, off).filter(|&p| p != 0 && p & 7 == 0);
    let owner = ptr(var, 0)?;
    let parts = ptr(owner, layout::NAVI_OWNER_PARTS.offset())?;
    if u64::from(layout::NAVI_PARTS_COUNT.copy(parts)?) <= layout::NAVI_PART {
        return None;
    }
    let array = ptr(parts, layout::NAVI_PARTS.offset())?;
    let part = ptr(array, 8 * layout::NAVI_PART)?;
    let vtable = ptr(part, 0)?;
    (mem::copy::<u64>(vtable, 0)? == class).then_some(part)
}

/// What Navi attends to now (`None` when nothing, Link is not present, or the build does not name her): the actor her
/// attention link names ([`layout::NAVI_ATTENTION`]), as QueryNaviGetAttentionActorLink reads it, and the kind
/// QueryNaviAttentionType answers. She attends to what Link can Z-target near him before the button is held, and to
/// what he is locked on to while it is. No lock, any thread, every read a copy that never faults (his presence check
/// included, as [`target`]'s): she updates on the game's threads, so a change may show a frame late; a link read while it changes reads as none. The kind is read after the link: when she
/// turns to another actor between the two reads, the kind may be the new one's for a frame.
#[must_use]
pub fn attention() -> Option<Attention> {
    now_actor_copied()?;
    let part = navi()?;
    let target = linked(part.checked_add(layout::NAVI_ATTENTION)?)?;
    let mode = layout::NAVI_MODE.copy(part)?;
    let kind = if mode == layout::NAVI_MODE_ATTEND { layout::NAVI_KIND.copy(part)? } else { mode };
    Some(Attention { target, kind })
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

    /// [`is_link_by`] with bounded reads, checked to agree with the copied reads [`target`] and [`attention`] use.
    fn is_link(actor: u64) -> bool {
        let read = is_link_by(actor, |f, b| f.read(b));
        assert_eq!(read, is_link_by(actor, |f, b| f.copy(b)), "bounded and copied reads agree");
        read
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

    /// The lock-on is the actor the attention system's link names, with its serial; none while the link's id is
    /// none, its handle names another id, the actor is being torn down, Link is absent, or the build names no
    /// attention system.
    #[test]
    fn the_target_is_the_attention_systems_lock_on_link() {
        const VAR: u64 = 0x8050_0000;
        const SYSTEM: u64 = 0x8051_0000;
        const HANDLE: u64 = 0x8052_0000;
        const NPC: u64 = 0x8053_0000;
        link();
        for a in [VAR, SYSTEM, HANDLE, NPC] {
            fake::map(a, 0x1000);
        }
        fake::write_u64(VAR, SYSTEM);
        let lock = SYSTEM + layout::ATTENTION_LOCK_ON;
        fake::write_u64(lock + 8, HANDLE);
        fake::write_u32(lock + 0x10, 7);
        fake::write_u32(HANDLE + 0x48, 7);
        fake::write_u64(HANDLE + 0x40, NPC);
        fake::write_u32(NPC + 0x2c, 4);
        fake::write_u32(NPC + 0x458, 1234);
        fake::set_now(1_000);
        seen(LINK);
        assert_eq!(target(), None, "the build names no attention system");
        assert_eq!(features() & field::TARGET, 0);
        locations::set(Location::player_attention, VAR);
        assert_ne!(features() & field::TARGET, 0);
        assert_eq!(target(), Some(crate::actors::ActorRef { address: NPC, serial: 1234 }));
        fake::write_u32(lock + 0x10, u32::MAX);
        assert_eq!(target(), None, "locked on to nothing");
        fake::write_u32(lock + 0x10, 8);
        assert_eq!(target(), None, "a handle of another id: a link read while it changes");
        fake::write_u32(lock + 0x10, 7);
        fake::write_u32(NPC + 0x2c, 9);
        assert_eq!(target(), None, "an actor being torn down");
        fake::write_u32(NPC + 0x2c, 4);
        fake::write_u64(VAR, 0);
        assert_eq!(target(), None, "no attention system yet");
        fake::write_u64(VAR, SYSTEM);
        assert!(target().is_some());
        fake::write_u64(MOVEMENT + 24, LINK + 8);
        assert_eq!(target(), None, "no Link");
    }

    /// Navi's attention is the actor her part's link names, with the kind while she attends (her mode otherwise); none
    /// while the link is empty, the part is not of her class, the table is too short, Link is absent, or the build
    /// does not name her.
    #[test]
    fn navis_attention_is_her_parts_link_and_kind() {
        const VAR: u64 = 0x8060_0000;
        const OWNER: u64 = 0x8061_0000;
        const PARTS: u64 = 0x8062_0000;
        const ARRAY: u64 = 0x8063_0000;
        const PART: u64 = 0x8064_0000;
        const VTABLE: u64 = 0x8065_0000;
        const HANDLE: u64 = 0x8066_0000;
        const NPC: u64 = 0x8067_0000;
        const CLASS: u64 = 0x8068_0000;
        link();
        for a in [VAR, OWNER, PARTS, ARRAY, PART, VTABLE, HANDLE, NPC] {
            fake::map(a, 0x2000);
        }
        fake::write_u64(VAR, OWNER);
        fake::write_u64(OWNER + layout::NAVI_OWNER_PARTS.offset(), PARTS);
        fake::write_u32(PARTS + layout::NAVI_PARTS_COUNT.offset(), 41);
        fake::write_u64(PARTS + layout::NAVI_PARTS.offset(), ARRAY);
        fake::write_u64(ARRAY + 8 * layout::NAVI_PART, PART);
        fake::write_u64(PART, VTABLE);
        fake::write_u64(VTABLE, CLASS);
        let at = PART + layout::NAVI_ATTENTION;
        fake::write_u64(at + 8, HANDLE);
        fake::write_u32(at + 0x10, 7);
        fake::write_u32(HANDLE + 0x48, 7);
        fake::write_u64(HANDLE + 0x40, NPC);
        fake::write_u32(NPC + 0x2c, 4);
        fake::write_u32(NPC + 0x458, 99);
        fake::write_u32(PART + layout::NAVI_MODE.offset(), layout::NAVI_MODE_ATTEND);
        fake::write_u32(PART + layout::NAVI_KIND.offset(), 2);
        fake::set_now(1_000);
        seen(LINK);
        assert_eq!(attention(), None, "the build does not name her");
        assert_eq!(features() & field::ATTENTION, 0);
        locations::set(Location::player_naviOwner, VAR);
        assert_eq!(features() & field::ATTENTION, 0, "her class not named");
        locations::set(Location::player_naviClass, CLASS);
        assert_ne!(features() & field::ATTENTION, 0);
        let npc = crate::actors::ActorRef { address: NPC, serial: 99 };
        assert_eq!(attention(), Some(Attention { target: npc, kind: 2 }));
        fake::write_u32(PART + layout::NAVI_MODE.offset(), 6);
        assert_eq!(attention(), Some(Attention { target: npc, kind: 6 }), "not attending: her mode");
        fake::write_u32(PART + layout::NAVI_MODE.offset(), layout::NAVI_MODE_ATTEND);
        fake::write_u32(at + 0x10, u32::MAX);
        assert_eq!(attention(), None, "attending to nothing");
        fake::write_u32(at + 0x10, 7);
        fake::write_u64(VTABLE, CLASS + 8);
        assert_eq!(attention(), None, "not her class");
        fake::write_u64(VTABLE, CLASS);
        fake::write_u32(PARTS + layout::NAVI_PARTS_COUNT.offset(), 34);
        assert_eq!(attention(), None, "a table without her index");
        fake::write_u32(PARTS + layout::NAVI_PARTS_COUNT.offset(), 41);
        assert!(attention().is_some());
        fake::write_u64(MOVEMENT + 24, LINK + 8);
        assert_eq!(attention(), None, "no Link");
    }
}
