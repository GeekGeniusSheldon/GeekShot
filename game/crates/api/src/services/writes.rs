//! Script mods' writes to the game's flags (writes.c): `game.flags.set` and `player.set`, checked at the call and
//! made after the frame's `update` listeners, in the order asked, each recorded in the undo journal.
//!
//! The rules are `game/modapi/schema/game.flags.toml`'s `[[writable]]`, `[[deny]]` and `[[range]]`, copied here as
//! consts ([`DENY`], [`RANGES`], the kinds' bounds); a test holds them to the generated bindings' `FLAG_DENY` and
//! `FLAG_RANGES` (the schema stays their one source: a change there changes these tables in the same commit). Every
//! write is checked in this order:
//!
//! | check | refused with |
//! |---|---|
//! | the acquire phase on the main thread | `ContextError` |
//! | a flag on the deny list, by hash | `WriteRefusedError` deny |
//! | the game in play | `false`, nothing written (not now, not for ever) |
//! | a flag the game has | `UnknownNameError` (`player.set`: false) |
//! | a switch or a counter | `WriteRefusedError` kind |
//! | the kind's values, then the flag's range (its bound read now) | `ArgumentError` |
//!
//! `player.set` checks every field before it queues any: all are written or none.
//!
//! Link's life: the game copies his life component into `PlayerStatus.Life` before his update, where his component's
//! write is made, so for [`LIFE_HOLD_FRAMES`] frames after a write of his life (or an undo of it) the flag is set to
//! his component's value when that is the value written and the flag is not (the game's own copy came first).
//!
//! Link's heart containers: `PlayerStatus.MaxLife` is a mirror too, of his life component's most life, which the game
//! copies into the flag each frame (a write of the flag alone was put back: the first game run, 2026-12-09). A write of
//! the flag also writes that ([`heart_pair_write`]), and an undo does the same. Lowering it below his life lowers his life
//! to it, a write of the life's own made then with the hearts; an undo restores both. The game puts the flag back to
//! the value before a write once, in the frame of the write (the game run of 2026-12-14: one frame later the flag
//! still read it, his component the new one), so it is held as his life is, for [`LIFE_HOLD_FRAMES`] frames after a
//! write or an undo of either: without it a call raising and filling his hearts was read for a frame with his life
//! above them.
//!
//! Link's magic: `PlayerStatus.MP` is a mirror. The game keeps his magic in a record among his components, keyed by the
//! flags' hashes (`PlayerStatus.MP`, `PlayerStatus.MPMax`, one more word, then the value: [`magic_key_at`]), and sets
//! the flag to it whenever they differ, so a write of the flag alone is undone on the next frame. A write of the flag
//! also writes that record ([`magic_home`], found by its key, as its place among his components is not fixed), and the
//! flag follows it; an undo does the same. With Link not there, only the flag is written, and the log says so.

use std::collections::VecDeque;

use game_sites::MainThread;

use crate::bindings::{GameMode, Permission, PlayerChanges};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::journal::{Ask, FlagKind, NativeChange, NativeWrite, UndoGame, Undone, Write};

use super::Services;
use super::game::flag_hash;

/// Writes all mods may queue in one frame (`MODRT_WRITES_A_FRAME`).
pub const WRITES_A_FRAME: usize = 64;
/// What a write of 0 to a tree's call's flag is called in the trace and the log ([`Services::flag_reset`]).
const RESET_CALL: &str = "behaviour.call";
/// Attempts kept for dev mode and the tests (`MODRT_WRITE_TRACE`).
pub const WRITE_TRACE: usize = 64;
/// Frames Link's life is held to a write (the site's frames to make it, and one).
pub const LIFE_HOLD_FRAMES: u32 = 4;
const LIFE_HOLD_TOLD: u32 = 3;
const LIFE_FLAG: &str = "PlayerStatus.Life";
const MAX_LIFE_FLAG: &str = "PlayerStatus.MaxLife";
const MAGIC_FLAG: &str = "PlayerStatus.MP";
const MAGIC_MAX_FLAG: &str = "PlayerStatus.MPMax";
/// Bytes of each of Link's components searched for his magic's record.
const MAGIC_SEARCH: usize = 0x2000;
/// Bytes of Link's components list read for the components to search.
const COMPONENTS_LIST: usize = 0x400;
/// The guest's page: a component's bytes are read a page at a time, and the search stops at the first page with no
/// memory behind it.
const GUEST_PAGE: u64 = 0x1000;

/// The flags no mod writes (game.flags.toml's `[[deny]]`), compared by hash.
pub const DENY: [&str; 4] =
    ["Sequence_IsChildhood", "Sequence_IsLoadingBanc", "MapIconDeactivateByAreaActor", "OptionData.VoiceLanguage"];

/// A flag bounded more than its kind (game.flags.toml's `[[range]]`).
#[derive(Debug, Clone, Copy)]
pub struct Range {
    /// The flag.
    pub flag: &'static str,
    /// The `PlayerChanges` field that writes it.
    pub field: &'static str,
    /// The least value.
    pub min: i64,
    /// The most value.
    pub max: i64,
    /// A flag bounding it from above, read at the call.
    pub max_flag: Option<&'static str>,
    /// A `PlayerState` field bounding it from above (the wallet's size, a flag with no name), read at the call.
    pub max_field: Option<&'static str>,
}

/// The ranges.
pub const RANGES: [Range; 3] = [
    Range { flag: MAX_LIFE_FLAG, field: "maxLife", min: 4, max: 80, max_flag: None, max_field: None },
    Range {
        flag: LIFE_FLAG,
        field: "life",
        min: 0,
        max: 2_147_483_647,
        max_flag: Some(MAX_LIFE_FLAG),
        max_field: Some("maxLife"),
    },
    Range {
        flag: "PlayerStatus.CurrentRupee",
        field: "rupees",
        min: 0,
        max: 1000,
        max_flag: None,
        max_field: Some("maxRupees"),
    },
];

/// What became of one write.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WriteStatus {
    /// Taken (queued, or made).
    Ok,
    /// Not now: outside play.
    Later,
    /// Refused, with this class.
    Refused(ErrorClass),
}

/// One attempt, for the trace.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct WriteAttempt {
    /// The mod.
    pub mod_id: ModId,
    /// The call (`game.flags.set`).
    pub call: &'static str,
    /// The flag's name.
    pub flag: String,
    /// The value asked.
    pub value: i64,
    /// The value before.
    pub before: i64,
    /// What became of it.
    pub status: WriteStatus,
}

#[derive(Debug, Clone)]
struct Pending {
    attempt: WriteAttempt,
    hash: u32,
    kind: FlagKind,
    first: bool,
    /// The call it was made by: a `player.set`'s writes are all made or none.
    batch: u32,
    /// The test runner's run whose setup queued it ([`crate::perms::Perms::setup_run`]): the write of Link's life
    /// component that goes with it is that setup's too.
    setup: Option<u64>,
}

/// The writes' state: the frame's queue, the trace, Link's life hold, each mod's count of writes taken.
#[derive(Default)]
pub(crate) struct Writes {
    queue: Vec<Pending>,
    /// The trees' calls' flags to set back to 0 that could not be yet, by mod and name ([`Services::resets_step`]).
    resets: Vec<(ModId, String)>,
    trace: VecDeque<WriteAttempt>,
    taken: std::collections::BTreeMap<ModId, u64>,
    pub(super) life: LifeHold,
    /// Link's heart containers held to a write of them, as his life is: the game puts the flag back a frame after one.
    pub(super) hearts: LifeHold,
    /// The calls' count, the next one's batch.
    batches: u32,
    /// Whether a write of Link's magic record was logged this session (later ones are not; a miss always is).
    magic_told: bool,
    /// The frame's counters as the writes and undos of this frame queued them (the game applies its adder's queue
    /// at its next update, so until then the live value is the one before): emptied as each frame's writes begin.
    pub(super) counters: Counters,
}

/// Counters by hash, each as this frame's writes and undos queued it.
pub(crate) type Counters = std::collections::HashMap<u32, i64>;

/// One of Link's life flags held to a write of it for a few frames ([`LIFE_HOLD_FRAMES`]): set to his life component's
/// value at each frame's start when that is the value written and the flag is not (the game's own copy came first).
#[derive(Default)]
pub(crate) struct LifeHold {
    frames: u32,
    step: u32,
    told: bool,
    writes: u32,
    value: i64,
}

impl LifeHold {
    /// Held to `value` from the next frame's start (the first few holds logged at info, the rest at debug).
    fn start(&mut self, value: i64) {
        self.value = value;
        self.frames = LIFE_HOLD_FRAMES;
        self.step = 0;
        self.told = self.writes < LIFE_HOLD_TOLD;
        self.writes += 1;
    }

    /// One frame's hold of `flag` to his component's value (`home`, read by `now`), and its log line.
    fn step(&mut self, what: &str, flag: &str, home: &str, now: fn(u64) -> Option<i32>) {
        if self.frames == 0 {
            return;
        }
        self.frames -= 1;
        self.step += 1;
        let hash = flag_hash(flag);
        let was = flag_now(hash, FlagKind::Int);
        let comp = game_core::player::actor().and_then(now);
        let set = matches!((was, comp), (Some(f), Some(c)) if i64::from(c) == self.value && f != i64::from(c))
            && flag_write(hash, FlagKind::Int, i64::from(comp.unwrap_or(0)));
        let line = format!(
            "mod runtime: Link's {what} written {}, frame +{}: {flag} {}, {home} {}{}",
            self.value,
            self.step,
            was.map_or("unread".into(), |f| f.to_string()),
            comp.map_or("unread".into(), |c| c.to_string()),
            if set { " (the game's copy came first: the flag set to his component's)" } else { "" }
        );
        if self.told { host_sys::log::info(&line) } else { host_sys::log::debug(&line) }
    }
}

impl Writes {
    fn record(&mut self, a: &WriteAttempt, why: &str) {
        if self.trace.len() == WRITE_TRACE {
            self.trace.pop_back();
        }
        self.trace.push_front(a.clone());
        match a.status {
            WriteStatus::Later => host_sys::log::debug(&format!(
                "mod runtime: {}: write not now (not in play): {} {} {}",
                a.mod_id, a.call, a.flag, a.value
            )),
            WriteStatus::Refused(c) => host_sys::log::debug(&format!(
                "mod runtime: {}: write refused: {} {} {} ({}: {why})",
                a.mod_id,
                a.call,
                a.flag,
                a.value,
                c.name()
            )),
            WriteStatus::Ok => {}
        }
    }

    /// A stopped mod's queued writes dropped.
    pub(crate) fn gone(&mut self, id: &ModId) {
        self.resets.retain(|(of, _)| of != id);
        let (gone, keep): (Vec<Pending>, Vec<Pending>) =
            std::mem::take(&mut self.queue).into_iter().partition(|p| &p.attempt.mod_id == id);
        self.queue = keep;
        for mut p in gone {
            p.attempt.status = WriteStatus::Refused(ErrorClass::WriteRefused);
            self.record(&p.attempt, "its mod stopped before the write was made");
        }
    }
}

/// A flag of that hash the game has: its kind's name and its value (`Err`: the game's flags are not made yet).
fn find(hash: u32) -> Result<Option<(&'static str, i64)>, ()> {
    use game_core::flags::FlagKind as K;
    let mgr = game_core::flags::GameData::current().ok_or(())?;
    if let Some(b) = mgr.bool(hash) {
        return Ok(Some(("bool", i64::from(b))));
    }
    if let Some(v) = mgr.number(K::Int, hash) {
        return Ok(Some(("int", v)));
    }
    // (the kinds no mod writes, named for the refusal's message)
    for (k, name) in [(K::Enum, "enum"), (K::UInt, "uint"), (K::Float, "float"), (K::Text, "text")] {
        if mgr.entry(k, hash).is_some() {
            return Ok(Some((name, 0)));
        }
    }
    Ok(None)
}

fn kind_bounds(kind: &str) -> Option<(FlagKind, i64, i64)> {
    match kind {
        "bool" => Some((FlagKind::Bool, 0, 1)),
        "int" => Some((FlagKind::Int, i64::from(i32::MIN), i64::from(i32::MAX))),
        _ => None,
    }
}

/// A flag's value now, by its kind.
pub(crate) fn flag_now(hash: u32, kind: FlagKind) -> Option<i64> {
    let mgr = game_core::flags::GameData::current()?;
    match kind {
        FlagKind::Bool => mgr.bool(hash).map(i64::from),
        FlagKind::Int => mgr.number(game_core::flags::FlagKind::Int, hash),
    }
}

/// Writes a flag: a switch through the game's own Bool setter (which queues the save's copy); a counter through the
/// game's Int adder with its difference from the live value, which queues the live value and the save's copy too
/// (#3719: a counter written in place was not in the game's next save). Link's life, hearts and magic are still written
/// in place: they are kept up against his own records frame by frame (`life_keep_step`, `magic_home_write`).
pub(crate) fn flag_write(hash: u32, kind: FlagKind, value: i64) -> bool {
    flag_write_in(hash, kind, value, &mut Counters::new())
}

/// Whether a flag is a counter written through the game's Int adder (Link's life, hearts and magic are written in
/// place: mirrors of his own records, read back at once by the checks of a later write of the same frame).
fn queued_counter(hash: u32, kind: FlagKind) -> bool {
    kind == FlagKind::Int
        && hash != flag_hash(LIFE_FLAG)
        && hash != flag_hash(MAX_LIFE_FLAG)
        && hash != flag_hash(MAGIC_FLAG)
}

/// A counter's value as this frame's writes left it: `counters`' (queued earlier this frame), else the live value.
fn counter_now(hash: u32, counters: &Counters) -> Option<i64> {
    counters.get(&hash).copied().or_else(|| flag_now(hash, FlagKind::Int))
}

/// Whether this build has the game's Int adder, which every counter write goes through.
fn int_adder_present() -> bool {
    game_core::call::func(game_core::locations::Location::flags_addInt).is_ok()
}

/// [`flag_write`] within a frame's writes: a counter's difference taken from its value in `counters` (what a write or
/// undo earlier this frame queued for it), and the value it is given recorded there. A difference beyond the adder's 32
/// bits is given in parts ([`int_parts`](game_core::flags::int_parts)).
fn flag_write_in(hash: u32, kind: FlagKind, value: i64, counters: &mut Counters) -> bool {
    let Some(mgr) = game_core::flags::GameData::current() else { return false };
    match kind {
        FlagKind::Bool => mgr.set_bool_queued(&mut game_core::call::OwnThread, hash, value != 0).is_ok(),
        FlagKind::Int if !queued_counter(hash, kind) => {
            i32::try_from(value).is_ok_and(|v| mgr.set_int(hash, v).is_ok())
        }
        FlagKind::Int => {
            if i32::try_from(value).is_err() {
                return false;
            }
            let Some(now) = counter_now(hash, counters) else { return false };
            let mut at = now;
            for part in game_core::flags::int_parts(value - now) {
                if mgr.add_int_queued(&mut game_core::call::OwnThread, hash, part).is_err() {
                    // (the parts given are queued: the counter is where they left it)
                    if at != now {
                        counters.insert(hash, at);
                    }
                    return false;
                }
                at += i64::from(part);
            }
            counters.insert(hash, value);
            true
        }
    }
}

/// A flag's range, by its hash: the one a write is made by, whatever name it was asked by.
fn range_of(hash: u32) -> Option<&'static Range> {
    RANGES.iter().find(|r| flag_hash(r.flag) == hash)
}

/// A range's bound now: the lesser of its max and its bounding flag's value; `None` when that cannot be read now.
fn bound_now(r: &Range) -> Option<i64> {
    // (only the wallet's size must read positive; a life maximum of 0 keeps the range check it had)
    let mut positive = false;
    let hash = match (r.max_flag, r.max_field) {
        (Some(f), _) => flag_hash(f),
        // (the wallet's size is the flag `player.state().maxRupees` reads, which has no name)
        (None, Some("maxRupees")) => {
            positive = true;
            game_core::layout::player::FLAG_MAX_RUPEES
        }
        (None, _) => return Some(r.max),
    };
    match find(hash) {
        Ok(Some((k, v))) if kind_bounds(k).is_some() && (!positive || v > 0) => Some(v.min(r.max)),
        _ => None,
    }
}

enum Checked {
    Take(Pending),
    Later(WriteAttempt),
}

impl Services {
    /// The checks of one write, without making it. A refusal is the attempt as recorded and its error (boxed: a refusal
    /// is rare, and both are large).
    fn write_check(
        &self,
        cx: &CallCx<'_>,
        call: &'static str,
        name: &str,
        value: i64,
        player: bool,
        bound: Option<i64>,
    ) -> Result<Checked, Box<(WriteAttempt, ApiError)>> {
        let flag: String = name.chars().take(80).map(|c| if (' '..='~').contains(&c) { c } else { '?' }).collect();
        let mut a = WriteAttempt { mod_id: cx.mod_id.clone(), call, flag, value, before: 0, status: WriteStatus::Ok };
        let fail = |mut a: WriteAttempt, e: ApiError| {
            a.status = WriteStatus::Refused(e.class);
            Err(Box::new((a, e)))
        };
        // (the token is made only by the acquire phase's run on the main thread)
        if cx.main().is_err() {
            return fail(
                a,
                ApiError::context("writes are made at the frame's acquire phase on the game's main thread only"),
            );
        }
        let hash = flag_hash(name);
        if let Some(d) = DENY.iter().find(|d| flag_hash(d) == hash) {
            let e = ApiError::new(
                ErrorClass::WriteRefused,
                format!("{name:?} is on the deny list ({d}): no mod writes it (docs/modding/writes.md)"),
            )
            .with_field(0, a.flag.clone())
            .with_field(1, "deny");
            return fail(a, e);
        }
        if self.game_mode() != GameMode::Play {
            a.status = WriteStatus::Later;
            return Ok(Checked::Later(a));
        }
        let (kind, before) = match find(hash) {
            Ok(Some(f)) => f,
            Err(()) => {
                a.status = WriteStatus::Later;
                return Ok(Checked::Later(a));
            }
            Ok(None) if player => {
                a.status = WriteStatus::Later;
                return Ok(Checked::Later(a));
            }
            Ok(None) => {
                return fail(
                    a,
                    ApiError::new(ErrorClass::UnknownName, format!("no flag named {name:?} in this game build")),
                );
            }
        };
        let Some((k, lo, hi)) = kind_bounds(kind) else {
            let e = ApiError::new(
                ErrorClass::WriteRefused,
                format!("{name:?} is a flag of a kind no mod writes ({kind}; only a switch or a counter)"),
            )
            .with_field(0, a.flag.clone())
            .with_field(1, "kind");
            return fail(a, e);
        };
        a.before = before;
        if queued_counter(hash, k) && !int_adder_present() {
            let e = ApiError::new(
                ErrorClass::WriteRefused,
                format!("{name:?} is a counter, and this game build has no Int adder to write it with"),
            )
            .with_field(0, a.flag.clone())
            .with_field(1, "kind");
            return fail(a, e);
        }
        if !(lo..=hi).contains(&value) {
            let m = format!("{value} is outside the values of {}'s kind, {kind}: {lo} to {hi}", a.flag);
            return fail(a, ApiError::argument(m));
        }
        if let Some(r) = range_of(hash) {
            // (`bound`: a bounding flag's value this call is about to write, which the flag does not have yet)
            let Some(max) = bound.or_else(|| self.bound_queued(r)).map_or_else(|| bound_now(r), |b| Some(b.min(r.max)))
            else {
                a.status = WriteStatus::Later;
                return Ok(Checked::Later(a));
            };
            if !(r.min..=max).contains(&value) {
                let m = format!(
                    "{value} is outside {:?}'s range, {} to {max}{}",
                    r.flag,
                    r.min,
                    r.max_flag.or(r.max_field).map_or(String::new(), |f| format!(" ({f} now)"))
                );
                return fail(a, ApiError::argument(m));
            }
        }
        if hash == flag_hash(MAX_LIFE_FLAG) && value % 4 != 0 {
            let m =
                format!("{value} is not a whole number of hearts: {MAX_LIFE_FLAG} is a multiple of 4 (quarter hearts)");
            return fail(a, ApiError::argument(m));
        }
        Ok(Checked::Take(Pending { attempt: a, hash, kind: k, first: false, batch: 0, setup: None }))
    }

    /// A bounding flag's value as this frame's queue leaves it: its last queued write (made before the write checked
    /// now, as the queue is made in order), or `None` with none queued. So `flags.set` of the hearts, then of a life up
    /// to them, is taken in one frame, as `player.set({ maxLife, life })` is.
    fn bound_queued(&self, r: &Range) -> Option<i64> {
        let hash = flag_hash(r.max_flag?);
        self.writes.borrow().queue.iter().rev().find(|p| p.hash == hash).map(|p| p.attempt.value)
    }

    fn enqueue(&self, id: &ModId, ps: Vec<Pending>) -> ApiResult<bool> {
        let mut w = self.writes.borrow_mut();
        if w.queue.len() + ps.len() > WRITES_A_FRAME {
            for mut p in ps {
                p.attempt.status = WriteStatus::Refused(ErrorClass::Limit);
                w.record(&p.attempt, "the frame's queue is full");
            }
            return Err(ApiError::limit(format!(
                "more than {WRITES_A_FRAME} writes in one frame (all mods together): nothing of this call was written"
            )));
        }
        w.batches += 1;
        let batch = w.batches;
        let setup = self.perms.borrow().setup_run(id.as_str());
        for mut p in ps {
            (p.batch, p.setup) = (batch, setup);
            let n = w.taken.entry(id.clone()).or_default();
            p.first = *n == 0;
            *n += 1;
            w.queue.push(p);
        }
        Ok(true)
    }

    /// `game.flags.set`.
    pub(crate) fn flag_set(&self, cx: &CallCx<'_>, name: &str, value: i64) -> ApiResult<bool> {
        match self.write_check(cx, "game.flags.set", name, value, false, None) {
            Ok(Checked::Later(a)) => {
                self.writes.borrow_mut().record(&a, "");
                Ok(false)
            }
            Ok(Checked::Take(p)) => self.enqueue(cx.mod_id, vec![p]),
            Err(refused) => {
                let (a, e) = *refused;
                self.writes.borrow_mut().record(&a, &e.message);
                Err(e)
            }
        }
    }

    /// `player.set`: every field checked before any is queued.
    pub(crate) fn player_set(&self, cx: &CallCx<'_>, changes: &PlayerChanges) -> ApiResult<bool> {
        let mut ps = Vec::new();
        // (hearts lowered below his life take his life down with them: made with the hearts, from his life then)
        for (field, v) in [("maxLife", changes.max_life), ("life", changes.life), ("rupees", changes.rupees)] {
            let Some(v) = v else { continue };
            let flag = RANGES.iter().find(|r| r.field == field).map_or("", |r| r.flag);
            let bound = if field == "life" { changes.max_life } else { None };
            match self.write_check(cx, "player.set", flag, v, true, bound) {
                Ok(Checked::Later(a)) => {
                    self.writes.borrow_mut().record(&a, "");
                    return Ok(false);
                }
                Ok(Checked::Take(p)) => ps.push(p),
                Err(refused) => {
                    let (a, e) = *refused;
                    self.writes.borrow_mut().record(&a, &e.message);
                    return Err(e);
                }
            }
        }
        if ps.is_empty() {
            return Err(ApiError::argument(
                "player.set was given no field to change (PlayerChanges: maxLife, life, rupees)",
            ));
        }
        self.enqueue(cx.mod_id, ps)
    }

    /// A tree's call's flag (`longshot/behaviour`'s `call`) set back to 0, so the tree's next set of it changes it: a
    /// write as [`Services::flag_set`]'s, made with the frame's. Out of play, before the game's flags are made or with
    /// the frame's writes full it waits for the first frame that can take it ([`Services::resets_step`]). A flag at 0
    /// needs none, and one asked again is made once, in its last place.
    ///
    /// # Errors
    ///
    /// Those of `game.flags.set`, but for a full frame; `PermissionError` though the reset would only wait.
    pub fn flag_reset(&self, cx: &CallCx<'_>, name: &str) -> ApiResult<()> {
        self.flag_keep(cx, name);
        // (whether it can be made now or waits: a mod that may not write hears it at the call, not never)
        if !self.holds_p(cx.mod_id, Permission::StateWrite) {
            return Err(ApiError::permission("state.write"));
        }
        if matches!(find(flag_hash(name)), Ok(Some((_, 0)))) {
            return Ok(());
        }
        match self.write_check(cx, RESET_CALL, name, 0, false, None) {
            Ok(Checked::Take(p)) if self.writes.borrow().queue.len() < WRITES_A_FRAME => {
                self.enqueue(cx.mod_id, vec![p])?;
            }
            Ok(_) => self.writes.borrow_mut().resets.push((cx.mod_id.clone(), name.to_owned())),
            Err(refused) => {
                let (a, e) = *refused;
                self.writes.borrow_mut().record(&a, &e.message);
                return Err(e);
            }
        }
        Ok(())
    }

    /// [`Services::flag_reset`] taken back, waiting or queued this frame: the flag stays as it is.
    pub fn flag_keep(&self, cx: &CallCx<'_>, name: &str) {
        let mut w = self.writes.borrow_mut();
        w.resets.retain(|(id, n)| id != cx.mod_id || n != name);
        w.queue.retain(|p| p.attempt.call != RESET_CALL || &p.attempt.mod_id != cx.mod_id || p.attempt.flag != name);
    }

    /// Before any script runs in the frame: the calls' flags still to set back queued first of the frame's writes, once
    /// the game is in play and has its flags. One at 0 by then, or that no write can change, is let go.
    pub(crate) fn resets_step(&mut self) {
        if !self.writes.get_mut().resets.is_empty() && self.game_mode() == GameMode::Play {
            self.resets_queue();
        }
    }

    fn resets_queue(&mut self) {
        for (id, name) in std::mem::take(&mut self.writes.get_mut().resets) {
            let hash = flag_hash(&name);
            let Ok(found) = find(hash) else {
                self.writes.get_mut().resets.push((id, name));
                continue;
            };
            let Some((kind, before)) = found.and_then(|(k, v)| Some((kind_bounds(k)?.0, v))) else { continue };
            if before == 0 || !self.holds_p(&id, Permission::StateWrite) {
                continue;
            }
            let attempt =
                WriteAttempt { mod_id: id, call: RESET_CALL, flag: name, value: 0, before, status: WriteStatus::Ok };
            let id = attempt.mod_id.clone();
            let p = Pending { attempt, hash, kind, first: false, batch: 0, setup: None };
            if self.enqueue(&id, vec![p.clone()]).is_err() {
                self.writes.get_mut().resets.push((id, p.attempt.flag));
            }
        }
    }

    /// The last writes tried, newest first (dev mode, the tests).
    #[must_use]
    pub fn write_trace(&self) -> Vec<WriteAttempt> {
        self.writes.borrow().trace.iter().cloned().collect()
    }

    /// At the start of the acquire phase, before any script runs: Link's life and heart containers held to a write of
    /// them.
    pub(crate) fn writes_frame_step(&mut self, _main: &MainThread) {
        let running = !self.running.get_mut().is_empty();
        let w = self.writes.get_mut();
        if !running {
            // (every mod gone: nothing of theirs is kept up)
            (w.life.frames, w.hearts.frames) = (0, 0);
            return;
        }
        w.hearts.step("heart containers", MAX_LIFE_FLAG, "his life component's most", game_core::actors::max_life_now);
        w.life.step("life", LIFE_FLAG, "his life component", game_core::actors::life_now);
    }

    /// After the frame's `update` listeners: the queued writes made, in the order asked, each journaled. Link's heart
    /// gauge is told once, when his heart containers changed.
    pub(crate) fn writes_apply_step(&mut self, main: &MainThread) {
        // (the counters queued last frame: the game has applied its queue since)
        self.writes.get_mut().counters.clear();
        let queue = std::mem::take(&mut self.writes.get_mut().queue);
        if self.running.get_mut().is_empty() {
            // (never a write with no mod running: what was queued goes with them)
            return;
        }
        let mut calls: Vec<Vec<Pending>> = Vec::new();
        for p in queue {
            match calls.last_mut() {
                Some(c) if c[0].batch == p.batch => c.push(p),
                _ => calls.push(vec![p]),
            }
        }
        let mut hearts = false;
        for call in calls {
            hearts |= self.make_call(main, call);
        }
        if hearts {
            hud_hearts_refresh();
        }
    }

    /// Why one call's writes cannot all be made now (checked against the game as the earlier writes left it, before any
    /// of them is made), or `None`.
    fn call_refusal(&self, main: &MainThread, call: &[Pending]) -> Option<&'static str> {
        if !self.writes_from(&call[0].attempt.mod_id) {
            return Some("its mod stopped before the write was made");
        }
        let hearts = call.iter().find(|p| p.hash == flag_hash(MAX_LIFE_FLAG)).map(|p| p.attempt.value);
        for p in call {
            if let Some(r) = range_of(p.hash) {
                // (a `life` is bounded by the hearts of its own call, which the flag does not have yet)
                let max = match (r.flag == LIFE_FLAG, hearts) {
                    (true, Some(h)) => Some(h.min(r.max)),
                    _ => bound_now(r),
                };
                if !max.is_some_and(|max| (r.min..=max).contains(&p.attempt.value)) {
                    return Some("outside its range when it was made");
                }
            }
        }
        if hearts.is_some() && game_core::player::actor().and_then(game_core::actors::max_life_now).is_none() {
            return Some("Link's life component was not found");
        }
        // (his life is written to his life component too, by the actors' queue: a write of his life, or of hearts
        // that may lower it, waits for it, as the game would copy the component back over a flag written alone)
        let life = call.iter().any(|p| p.hash == flag_hash(LIFE_FLAG));
        // (a life of 0 is his defeat, made through the game's damage path as `player.kill` makes it)
        let defeat = call.iter().any(|p| p.hash == flag_hash(LIFE_FLAG) && p.attempt.value == 0);
        if defeat && !game_core::actors::features().contains(game_core::actors::Features::DAMAGE) {
            return Some("Link cannot be defeated by a write in this build");
        }
        // (room for the most one call writes of him, all checked before any is made: its life or defeat, and the life
        // its lowered hearts bring with them)
        ((life || hearts.is_some()) && !self.actor_player_life_ready(main, &call[0].attempt.mod_id, 2))
            .then_some("Link's life cannot be written to his life component now")
    }

    /// One call's writes made, all or none: each applied in order (a lowering of his hearts below his life brings a
    /// write of his life with it); when one is not taken, those before it are put back and none is journaled. Then
    /// each is journaled and logged, with what mirrors it. Whether Link's heart containers changed.
    fn make_call(&mut self, main: &MainThread, call: Vec<Pending>) -> bool {
        if let Some(why) = self.call_refusal(main, &call) {
            self.refuse_call(call, why);
            return false;
        }
        let mut made: Vec<Pending> = Vec::new();
        let mut rest = call.into_iter();
        while let Some(p) = rest.next() {
            if let Err(p) = self.apply_pending(p, &mut made) {
                host_sys::log::warn(&format!(
                    "mod runtime: {}: the game did not take the write of {} {} {} (its flag moved, or its setter is \
                     missing): none of its call made",
                    p.attempt.mod_id, p.attempt.call, p.attempt.flag, p.attempt.value
                ));
                for m in made.iter().rev() {
                    put_back(m, &mut self.writes.get_mut().counters);
                }
                let refused = made.into_iter().chain(std::iter::once(p)).chain(rest);
                self.refuse_call(refused.collect(), "the game did not take it");
                return false;
            }
        }
        made.into_iter().fold(false, |hearts, p| self.commit_pending(main, p) | hearts)
    }

    /// A call's writes refused at the frame's end, each traced with `why`.
    fn refuse_call(&mut self, call: Vec<Pending>, why: &str) {
        for mut p in call {
            host_sys::log::warn(&format!(
                "mod runtime: {}: {} {} {} not made: {why}",
                p.attempt.mod_id, p.attempt.call, p.attempt.flag, p.attempt.value
            ));
            p.attempt.status = WriteStatus::Refused(ErrorClass::WriteRefused);
            self.writes.get_mut().record(&p.attempt, why);
        }
    }

    /// One queued write applied to the game: its flag, and Link's life component's most life with the hearts (both or
    /// neither); `before` is what it replaced, the game as the earlier writes left it. Hearts lowered below his life
    /// bring a write of his life down to them, applied before them: a write of its own, journaled before the hearts, so
    /// an undo (newest first) puts the hearts back before the life they held, and his life is never above his hearts.
    /// Each applied write is pushed to `made`; the write not taken is given back.
    fn apply_pending(&mut self, mut p: Pending, made: &mut Vec<Pending>) -> Result<(), Pending> {
        let (life_hash, max_life_hash) = (flag_hash(LIFE_FLAG), flag_hash(MAX_LIFE_FLAG));
        if p.hash == max_life_hash
            && let Some(life) = flag_now(life_hash, FlagKind::Int).filter(|&l| l > p.attempt.value)
        {
            let mut a = p.attempt.clone();
            (a.flag, a.before) = (LIFE_FLAG.into(), life);
            if !flag_write(life_hash, FlagKind::Int, a.value) {
                return Err(p);
            }
            made.push(Pending {
                attempt: a,
                hash: life_hash,
                kind: FlagKind::Int,
                first: false,
                batch: p.batch,
                setup: p.setup,
            });
        }
        let counters = &mut self.writes.get_mut().counters;
        // (a counter's value before is the one its difference is taken from: what this frame queued, else live)
        let now = if queued_counter(p.hash, p.kind) { counter_now(p.hash, counters) } else { flag_now(p.hash, p.kind) };
        p.attempt.before = now.unwrap_or(p.attempt.before);
        let taken = if p.hash == max_life_hash {
            heart_pair_write(p.hash, p.kind, p.attempt.value, game_core::actors::set_max_life, counters)
        } else {
            flag_write_in(p.hash, p.kind, p.attempt.value, counters)
        };
        if !taken {
            return Err(p);
        }
        made.push(p);
        Ok(())
    }

    /// One applied write committed: traced, journaled, its mirrors written (Link's magic record, his life component
    /// through the actors' queue, or his defeat for a life of 0) and logged. Whether Link's heart containers changed.
    fn commit_pending(&mut self, main: &MainThread, p: Pending) -> bool {
        let id = p.attempt.mod_id.clone();
        let before = p.attempt.before;
        let defeat = p.hash == flag_hash(LIFE_FLAG) && p.attempt.value == 0;
        self.writes.get_mut().record(&p.attempt, "");
        if !defeat {
            // (a defeat is not undone, as `player.kill`'s is not: putting his life back would stand a fallen Link up)
            self.journal.get_mut().write(
                main,
                &id,
                Write::Flag {
                    hash: p.hash,
                    kind: p.kind,
                    name: p.attempt.flag.clone(),
                    before,
                    after: p.attempt.value,
                },
            );
        }
        if p.hash == flag_hash(MAGIC_FLAG) {
            // (Link's magic: his record too, which the flag mirrors)
            let home = magic_home_write(p.attempt.value);
            let w = self.writes.get_mut();
            if home.is_none() {
                host_sys::log::info(&format!(
                    "mod runtime: {id}: Link's magic written {} to its flag only: his record was not found (the game may put it back)",
                    p.attempt.value
                ));
            } else if !w.magic_told {
                w.magic_told = true;
                host_sys::log::info(&format!(
                    "mod runtime: {id}: Link's magic written {} to his record too",
                    p.attempt.value
                ));
            }
        }
        if p.hash == flag_hash(LIFE_FLAG) {
            // (Link's life: his life component too, checked ready for it by `call_refusal`; 0 is his defeat)
            let home = if defeat {
                self.kill_link(main, &id, p.setup).unwrap_or(false)
            } else {
                self.actor_player_life(main, &id, p.setup, p.attempt.value)
            };
            if !home {
                host_sys::log::warn(&format!(
                    "mod runtime: {id}: Link's life written {} to its flag only: his life component could not be \
                     written (the game may put it back)",
                    p.attempt.value
                ));
            }
            self.writes.get_mut().life.start(p.attempt.value);
        }
        if p.hash == flag_hash(MAX_LIFE_FLAG) {
            self.writes.get_mut().hearts.start(p.attempt.value);
        }
        let line = format!(
            "mod runtime: {id}: {}{} {} {} -> {}",
            if p.first { "changed the game (state.write; later writes at debug): " } else { "write: " },
            p.attempt.call,
            p.attempt.flag,
            before,
            p.attempt.value
        );
        if p.first {
            host_sys::log::info(&line)
        } else {
            host_sys::log::debug(&line)
        }
        p.hash == flag_hash(MAX_LIFE_FLAG) && before != p.attempt.value
    }
}

/// An applied write of a call put back when a later one of it was not taken: its flag to what it replaced, and Link's
/// life component's most life with the hearts.
fn put_back(p: &Pending, counters: &mut Counters) {
    let (value, back) = (p.attempt.value, p.attempt.before);
    let ok = if p.hash == flag_hash(MAX_LIFE_FLAG) {
        heart_pair_write(p.hash, p.kind, back, game_core::actors::set_max_life, counters)
    } else {
        flag_write_in(p.hash, p.kind, back, counters)
    };
    if !ok {
        host_sys::log::warn(&format!(
            "mod runtime: {}: {} {} could not be put back from {value} to {back}",
            p.attempt.mod_id, p.attempt.call, p.attempt.flag
        ));
    }
}

/// The game's half of the journal's undo, over `game-core` (main thread, the acquire phase).
pub(crate) struct GameUndo<'a> {
    /// The main thread's token.
    pub main: &'a MainThread,
    /// The frame's counters as its writes queued them, which its undos read and add to.
    pub counters: &'a mut Counters,
    /// Link's life and heart containers held to what an undo put back, as to a write.
    pub life: &'a mut LifeHold,
    /// See `life`.
    pub hearts: &'a mut LifeHold,
}

impl UndoGame for GameUndo<'_> {
    fn flag_value(&mut self, hash: u32, kind: FlagKind) -> Option<i64> {
        if queued_counter(hash, kind) { counter_now(hash, self.counters) } else { flag_now(hash, kind) }
    }
    fn flag_ready(&mut self, hash: u32) -> bool {
        // (Link's magic: his record must be there to be put back with the flag, or the game copies the mod's value
        // back into the flag; while he is not, the undo waits)
        (hash != flag_hash(MAGIC_FLAG) || magic_home().is_some())
            && ((hash != flag_hash(MAX_LIFE_FLAG) && hash != flag_hash(LIFE_FLAG))
                || game_core::player::actor().is_some())
    }
    fn flag_write(&mut self, hash: u32, kind: FlagKind, value: i64) -> bool {
        if hash == flag_hash(MAGIC_FLAG) {
            // (his record first, which the flag mirrors: without it the flag is left as it is)
            return magic_home_write(value).is_some() && flag_write(hash, kind, value);
        }
        if hash == flag_hash(MAX_LIFE_FLAG) {
            // (his life component's too, which the flag mirrors; his life first brought down to the hearts put back,
            // when the game gave him more since; then his heart gauge)
            let life = flag_now(flag_hash(LIFE_FLAG), FlagKind::Int).filter(|&l| l > value);
            if let Some(l) = life
                && !heart_pair_write(
                    flag_hash(LIFE_FLAG),
                    FlagKind::Int,
                    value,
                    game_core::actors::set_life,
                    self.counters,
                )
            {
                host_sys::log::warn(&format!("mod runtime: Link's life {l} could not be taken down to {value} hearts"));
                return false;
            }
            if life.is_some() {
                self.life.start(value);
            }
            let made = heart_pair_write(hash, kind, value, game_core::actors::set_max_life, self.counters);
            if made {
                self.hearts.start(value);
                hud_hearts_refresh();
            }
            return made;
        }
        if hash == flag_hash(LIFE_FLAG) {
            // (his life component's too: the game copies it into the flag, so a flag alone is put back; never above the
            // hearts he has now, which another write may have lowered since)
            let most = game_core::player::actor().and_then(game_core::actors::max_life_now).map_or(value, i64::from);
            let made = heart_pair_write(hash, kind, value.min(most), game_core::actors::set_life, self.counters);
            if made {
                self.life.start(value.min(most));
            }
            return made;
        }
        flag_write_in(hash, kind, value, self.counters)
    }
    fn undo_native(&mut self, write: &NativeWrite) -> Undone {
        use game_core::{gear, magic, quick_select};
        let restored = match write {
            NativeWrite::Equipment(NativeChange { before, after }) => {
                let Some(now) = gear::assignment(after.slot).filter(|now| now.age == after.age) else {
                    return Undone::Later;
                };
                now == *after && gear::restore(before)
            }
            NativeWrite::Shortcut(NativeChange { before, after }) => {
                let Some(now) = quick_select::selection().filter(|now| now.age == after.age) else {
                    return Undone::Later;
                };
                now == *after && quick_select::restore(before)
            }
            NativeWrite::Magic(NativeChange { before, after }) => {
                let Some(now) = magic::read() else { return Undone::Later };
                now == *after && magic::restore(*before)
            }
        };
        if restored { Undone::Yes } else { Undone::Left }
    }
    fn items_ready(&mut self) -> bool {
        game_core::items::ready()
    }
    fn items_readable(&mut self) -> bool {
        game_core::items::readable()
    }
    fn items_held(&mut self, item: &str) -> u32 {
        game_core::items::held(item).and_then(|n| u32::try_from(n).ok()).unwrap_or(0)
    }
    fn items_take(&mut self, item: &str, count: u32) -> Ask {
        use game_core::items::GiveError;
        let Ok(count) = i32::try_from(count) else { return Ask::No };
        match game_core::items::take_back(self.main, item, count) {
            Ok(_) => Ask::Asked,
            Err(GiveError::NotNow) => Ask::NotNow,
            Err(GiveError::Refused) => Ask::No,
        }
    }
    fn items_give(&mut self, item: &str, count: u32) -> Ask {
        use game_core::items::{GiveError, Given};
        let Ok(count) = i32::try_from(count) else { return Ask::No };
        // (no tag: what it added is still the give's, so a pouch with no room answers `Full`; the item it took, no
        // gift's in its place)
        match game_core::items::give_back(self.main, item, count) {
            Ok(Given::Taken(_)) => Ask::Asked,
            Ok(Given::Full { .. }) | Err(GiveError::Refused) => Ask::No,
            Err(GiveError::NotNow) => Ask::NotNow,
        }
    }
    fn placement_value(&mut self, id: u64) -> Option<bool> {
        let mgr = game_core::flags::GameData::current()?;
        mgr.bool64(id, &mut game_core::flags::Bool64Cursor::default())
    }
    fn placement_write(&mut self, id: u64, value: bool) -> bool {
        game_core::spawn::respawn_set(self.main, id, value)
    }
    fn memory_read(&mut self, addr: u64, len: usize) -> Option<Vec<u8>> {
        let mut buf = vec![0; len];
        game_core::mem::read_bytes(addr, 0, &mut buf).then_some(buf)
    }
    fn memory_write(&mut self, addr: u64, bytes: &[u8]) -> bool {
        game_core::mem::write_bytes(addr, 0, bytes)
    }
}

/// Where in `bytes` Link's magic record has its value: 0xc past a 4-aligned key of the little-endian hashes `mp`,
/// `mp_max` (the record: `MP`, `MPMax`, one more word, the value). `None` without the key, or with no room for the value.
fn magic_key_at(bytes: &[u8], mp: u32, mp_max: u32) -> Option<usize> {
    let key = [mp.to_le_bytes(), mp_max.to_le_bytes()].concat();
    (0..=bytes.len().checked_sub(0x10)?).step_by(4).find(|&o| bytes[o..o + 8] == key[..]).map(|o| o + 0xc)
}

/// Where Link's magic is kept ([`magic_home_of`] his actor). Found again at each write, as his components are made
/// again with him. `None` while he is not there or no component holds it.
fn magic_home() -> Option<u64> {
    magic_home_of(game_core::player::actor()?)
}

/// Where `actor`'s magic record has its value: each component its components list points to is searched (up to
/// [`MAGIC_SEARCH`] bytes) for the record's key. Every read is the host's copy that never faults
/// (`host_sys::mem::copy_out`): a word of the list that is no live component, or a component's page the game has given
/// back, is passed over and never touched, so the search commits no memory (Windows commits a page a plain read
/// touches). A component is read a page at a time and its search stops at the first page that cannot be read.
fn magic_home_of(actor: u64) -> Option<u64> {
    let components = game_core::layout::actors::COMPONENTS.read_ptr(actor).filter(|&c| c != 0)?;
    let mut list = vec![0; COMPONENTS_LIST];
    if !host_sys::mem::copy_out(components, &mut list) {
        return None;
    }
    let (mp, mp_max) = (flag_hash(MAGIC_FLAG), flag_hash(MAGIC_MAX_FLAG));
    let mut seen = std::collections::BTreeSet::new();
    let mut buf = Vec::with_capacity(MAGIC_SEARCH);
    for word in list.as_chunks::<8>().0 {
        let at = u64::from_le_bytes(*word);
        if at == 0 || at % 8 != 0 || !seen.insert(at) {
            continue;
        }
        let Some(end) = at.checked_add(MAGIC_SEARCH as u64) else { continue };
        buf.clear();
        let mut from = at;
        while from < end {
            let to = ((from / GUEST_PAGE + 1) * GUEST_PAGE).min(end);
            let mut page = vec![0; (to - from) as usize];
            if !host_sys::mem::copy_out(from, &mut page) {
                break;
            }
            buf.extend_from_slice(&page);
            from = to;
        }
        if let Some(o) = magic_key_at(&buf, mp, mp_max) {
            return Some(at + o as u64);
        }
    }
    None
}

/// Link's heart gauge told his heart containers were written: it takes them as the game's own action has it do when a
/// heart is given (`game_core::heart_gauge`), where a write of the flags alone left it drawing what it held.
pub(super) fn hud_hearts_refresh() {
    match game_core::heart_gauge::refresh(&mut game_core::call::OwnThread) {
        Ok(true) => {}
        Ok(false) => {
            host_sys::log::debug("mod runtime: Link's heart gauge is not there: it takes the hearts when it is")
        }
        Err(e) => host_sys::log::info(&format!("mod runtime: Link's heart gauge was not refreshed: {e}")),
    }
}

/// A flag of Link's life or heart containers written with its home in his life component (`home` writes it there), both
/// or neither: the home first, put back when the flag is not taken. Whether it was.
fn heart_pair_write(
    hash: u32,
    kind: FlagKind,
    value: i64,
    home: fn(u64, i32) -> bool,
    counters: &mut Counters,
) -> bool {
    let (Some(link), Ok(v)) = (game_core::player::actor(), i32::try_from(value)) else { return false };
    let was = if hash == flag_hash(MAX_LIFE_FLAG) {
        game_core::actors::max_life_now(link)
    } else {
        game_core::actors::life_now(link)
    };
    let Some(was) = was else { return false };
    if !home(link, v) {
        return false;
    }
    flag_write_in(hash, kind, value, counters) || {
        home(link, was);
        false
    }
}

/// Writes Link's magic to his record ([`magic_home`]) as the game keeps it, an i32, in one store (a reader on another
/// thread sees the old value or the new one): where, or `None` when it was not found or the value is no i32.
fn magic_home_write(value: i64) -> Option<u64> {
    let v = i32::try_from(value).ok()?;
    let at = magic_home()?;
    game_core::mem::write::<i32>(at, 0, v).then_some(at)
}

#[cfg(test)]
mod tests {
    use super::*;

    const MGR: u64 = 0x8000_0000;
    const ENTRIES: u64 = 0x8002_0000;
    const ADDER: u64 = 0x8004_0000;
    const COUNTER: u32 = 0x1234_5679;

    /// A fake game with one Int flag, `COUNTER`, its live value `live`, and the game's Int adder, whose deltas are
    /// recorded (and not applied: the game applies its queue at its next update) in what it returns.
    fn fake_counter(live: i32) -> std::rc::Rc<std::cell::RefCell<Vec<i32>>> {
        fake_int(COUNTER, live)
    }

    /// [`fake_counter`] of the flag of that hash.
    fn fake_int(hash: u32, live: i32) -> std::rc::Rc<std::cell::RefCell<Vec<i32>>> {
        use game_core::locations::{Location, fake as places};
        use host_sys::fake;
        const TABLE: u64 = 0x8001_0000;
        const HOLDER: u64 = 0x8003_0000;
        fake::reset();
        places::reset();
        for at in [MGR, TABLE, ENTRIES, HOLDER] {
            fake::map(at, 0x2000);
        }
        fake::write_u64(HOLDER, HOLDER + 0x100);
        fake::write_u64(HOLDER + 0x100, MGR);
        places::set(Location::flags_manager, HOLDER);
        let c = game_core::flags::FlagKind::Int.container();
        fake::write_u32(MGR + c.at + 8, 1);
        fake::write_u64(MGR + c.at + 16, ENTRIES);
        fake::write_u64(MGR + c.at + 24, TABLE);
        fake::write_u32(MGR + c.at + 36, 4);
        fake::write_u32(TABLE + u64::from(hash % 4) * 8, hash);
        #[allow(clippy::cast_sign_loss, reason = "the value's 32 bits")]
        fake::write_u32(ENTRIES + c.value, live as u32);
        let added = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
        let seen = std::rc::Rc::clone(&added);
        fake::add_function(ADDER, move |a| {
            if a[0] == MGR && a[2] == u64::from(hash) {
                #[allow(clippy::cast_possible_truncation, reason = "the adder's delta is its 32 bits")]
                seen.borrow_mut().push(a[1] as u32 as i32);
            }
            host_sys::call::CallResult::default()
        });
        places::set(Location::flags_addInt, ADDER);
        fake::set_own_sp(Some(0x7000)); // (the acquire phase's main thread is a guest thread)
        added
    }

    #[test]
    fn a_counters_write_goes_through_the_games_adder_so_the_save_keeps_it() {
        // (#3719: `game.flags.set` on a counter wrote only its live value, so the game's next save, made from the
        // save's copy, kept the old one: a dungeon's small keys back to 0 after a load. The game's own Int adder
        // queues the change for the live value and the save's copy, as the Bool setter does for a switch.)
        let added = fake_counter(1);
        assert!(int_adder_present());
        assert!(flag_write(COUNTER, FlagKind::Int, 3));
        assert_eq!(added.take(), [2], "1 -> 3: the game's adder given +2, which queues the save's copy too");
        assert!(flag_write(COUNTER, FlagKind::Int, 0));
        assert_eq!(added.take(), [-1], "1 -> 0: -1 (the live value is the game's until its queue is applied)");
        let mut counters = Counters::from([(COUNTER, 3)]);
        assert!(flag_write_in(COUNTER, FlagKind::Int, 4, &mut counters));
        assert_eq!(added.take(), [1], "a second write in the same frame, after 1 -> 3 queued: 3 -> 4, +1, not +3");
        assert_eq!(counters[&COUNTER], 4);
        assert!(flag_write(COUNTER, FlagKind::Int, 1));
        assert!(added.take().is_empty(), "the value it has: nothing added");
    }

    #[test]
    fn a_counter_takes_any_i32_from_any_i32() {
        // (the review of #3766, F3: -1 -> i32::MAX is a difference of 2^31, past the adder's 32 bits: given in parts)
        let added = fake_counter(-1);
        assert!(flag_write(COUNTER, FlagKind::Int, i64::from(i32::MAX)));
        let parts = added.take();
        assert_eq!(parts.iter().map(|&d| i64::from(d)).sum::<i64>(), i64::from(i32::MAX) + 1, "{parts:?}");
        let added = fake_counter(i32::MAX);
        assert!(flag_write(COUNTER, FlagKind::Int, i64::from(i32::MIN)));
        let parts = added.take();
        assert_eq!(parts.iter().map(|&d| i64::from(d)).sum::<i64>(), i64::from(i32::MIN) - i64::from(i32::MAX));
        assert!(!flag_write(COUNTER, FlagKind::Int, i64::from(i32::MAX) + 1), "no i32: refused");
    }

    /// A queued write of `value` to [`COUNTER`] by `id`, its live value 1 when it was asked.
    fn counter_write(id: &ModId, value: i64) -> Pending {
        let attempt = WriteAttempt {
            mod_id: id.clone(),
            call: "game.flags.set",
            flag: "Counter".into(),
            value,
            before: 1,
            status: WriteStatus::Ok,
        };
        Pending { attempt, hash: COUNTER, kind: FlagKind::Int, first: false, batch: 0, setup: None }
    }

    #[test]
    fn a_calls_flag_waits_for_the_games_flags_and_is_set_back_unless_kept() {
        use crate::perms::Grants;
        const PING: &str = "M1a2b3c4d.Ping";
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::default()));
        let id = ModId::new("app/w");
        s.running.get_mut().insert(id.clone(), false);
        s.perms.get_mut().started(id.as_str(), Grants::from_names(["state.write"]));
        let mut host = crate::call::Unasked;
        let cx = CallCx::on_main(&main, &id, &mut host);
        // (the frame as `acquire` runs it, in play)
        let frame = |s: &mut Services| {
            s.resets_queue();
            s.writes_apply_step(&main);
        };
        // (a call at the mod's start, the game's flags not made: its flag first seen at 1)
        game_core::locations::fake::reset();
        s.flag_reset(&cx, PING).unwrap();
        frame(&mut s);
        assert_eq!(s.writes.get_mut().resets.len(), 1, "it waits for the flags");
        let added = fake_int(flag_hash(PING), 1);
        frame(&mut s);
        assert_eq!(added.take(), [-1], "set back once the flag is there");
        frame(&mut s);
        assert!(added.take().is_empty(), "once");
        // (one ended while it waits, and one ended in the frame it was queued)
        s.flag_reset(&cx, PING).unwrap();
        s.flag_keep(&cx, PING);
        frame(&mut s);
        s.flag_reset(&cx, PING).unwrap();
        s.resets_queue();
        s.flag_keep(&cx, PING);
        s.writes_apply_step(&main);
        assert!(added.take().is_empty(), "no write after its call ended");
        // (its mod stopped)
        s.flag_reset(&cx, PING).unwrap();
        s.writes.get_mut().gone(&id);
        frame(&mut s);
        assert!(added.take().is_empty());
    }

    #[test]
    fn a_calls_flag_is_never_left_waiting_for_a_mod_that_may_not_write() {
        use crate::perms::Grants;
        const PING: &str = "M1a2b3c4d.Ping";
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::default()));
        let id = ModId::new("app/r");
        s.running.get_mut().insert(id.clone(), false);
        s.perms.get_mut().started(id.as_str(), Grants::from_names(["state.read"]));
        let mut host = crate::call::Unasked;
        let cx = CallCx::on_main(&main, &id, &mut host);
        // (the game's flags not made: the reset would wait)
        game_core::locations::fake::reset();
        assert_eq!(s.flag_reset(&cx, PING).map_err(|e| e.class), Err(ErrorClass::Permission));
        assert!(s.writes.get_mut().resets.is_empty(), "nothing waits for a write it may not make");
    }

    #[test]
    fn calls_flags_past_a_frames_writes_wait_for_the_next_frames() {
        use crate::perms::Grants;
        // (three mods at their 32 calls each: 96 resets waiting, 64 writes a frame)
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::default()));
        let _added = fake_int(flag_hash("M1a2b3c4d.Ping"), 1);
        for m in 0..3 {
            let id = ModId::new(format!("app/m{m}"));
            s.running.get_mut().insert(id.clone(), false);
            s.perms.get_mut().started(id.as_str(), Grants::from_names(["state.write"]));
            // (the fake game has the one flag: each mod's 32 are of it, told apart by their mod alone)
            s.writes.get_mut().resets.extend((0..32).map(|_| (id.clone(), "M1a2b3c4d.Ping".to_owned())));
        }
        let mut left = Vec::new();
        for _ in 0..3 {
            s.resets_queue();
            left.push((s.writes.get_mut().queue.len(), s.writes.get_mut().resets.len()));
            s.writes_apply_step(&main);
        }
        assert_eq!(
            left,
            [(WRITES_A_FRAME, 32), (32, 0), (0, 0)],
            "the first 64, then the rest, none lost or made twice"
        );
    }

    #[test]
    fn a_running_mods_tests_writes_are_made() {
        // (a mod's tests run as "tests:<id>", which is never in the running mods: their writes were all refused in the
        // game as a stopped mod's)
        use crate::perms::Grants;
        let added = fake_counter(1);
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::default()));
        // (another mod runs throughout, so each write is looked at)
        for id in ["app/w", "app/other"] {
            s.running.get_mut().insert(ModId::new(id), false);
        }
        let runner = ModId::new("tests:app/w");
        let write = |s: &mut Services| {
            s.writes.get_mut().queue.push(counter_write(&runner, 5));
            s.writes_apply_step(&main);
            s.write_trace()[0].status
        };
        let refused = WriteStatus::Refused(ErrorClass::WriteRefused);
        assert_eq!(write(&mut s), refused, "a running mod that has no runner now");
        s.perms.get_mut().runner_of(runner.as_str(), "app/w", Grants::default());
        assert_eq!(write(&mut s), WriteStatus::Ok, "its tests write as it does");
        assert_eq!(added.take(), [4], "1 -> 5");
        assert_eq!(s.journal.get_mut().flag_writes(&runner), [(1, 5)], "the runner's own to undo at its stop");
        s.perms.get_mut().runner_of("tests:app/other", "app/other", Grants::default());
        assert_eq!(write(&mut s), refused, "another mod's runner was made since");
        s.perms.get_mut().runner_of(runner.as_str(), "app/w", Grants::default());
        s.running.get_mut().remove(&ModId::new("app/w"));
        assert_eq!(write(&mut s), refused, "its mod stopped");
        assert!(added.take().is_empty(), "no refused write reached the game");
    }

    #[test]
    fn writes_to_one_counter_in_one_frame_follow_each_other_through_the_apply_pass() {
        // (the review of #3766, F5 and F2: two mods' writes to one counter in a frame, the live value left at 1 by the
        // fake adder: the second's difference is from the first's 3, and its journal's before is 3)
        let added = fake_counter(1);
        let mut services = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::default()));
        let main = MainThread::for_tests();
        let (a, b) = (ModId::new("a/x"), ModId::new("b/y"));
        for (id, value) in [(&a, 3), (&b, 1)] {
            services.running.get_mut().insert(id.clone(), false);
            services.writes.get_mut().queue.push(counter_write(id, value));
        }
        services.writes_apply_step(&main);
        assert_eq!(added.take(), [2, -2], "1 -> 3, then 3 -> 1");
        assert_eq!(services.writes.get_mut().counters[&COUNTER], 1);
        let befores: Vec<i64> = [&a, &b]
            .iter()
            .flat_map(|id| services.journal.get_mut().flag_writes(id))
            .map(|(before, _)| before)
            .collect();
        assert_eq!(befores, [1, 3], "b's write journaled 3 -> 1, which its undo puts back to a's 3");
    }

    #[test]
    fn an_undo_reads_the_counter_as_this_frames_writes_left_it() {
        // (the review of #3766, F1: a mod's undo in the frame another mod's write queued 3 -> 5 reads 5, not the live 3,
        // and gives the difference from 5)
        let added = fake_counter(3);
        let main = MainThread::for_tests();
        let mut counters = Counters::from([(COUNTER, 5)]);
        let (mut life, mut hearts) = (LifeHold::default(), LifeHold::default());
        let mut undo = GameUndo { main: &main, counters: &mut counters, life: &mut life, hearts: &mut hearts };
        assert_eq!(undo.flag_value(COUNTER, FlagKind::Int), Some(5));
        assert!(UndoGame::flag_write(&mut undo, COUNTER, FlagKind::Int, 1));
        assert_eq!(added.take(), [-4], "5 -> 1");
        assert_eq!(counters[&COUNTER], 1);
    }

    #[test]
    fn links_magic_record_is_found_by_its_key() {
        let (mp, max) = (flag_hash(MAGIC_FLAG), flag_hash(MAGIC_MAX_FLAG));
        let with = |at: usize, len: usize, words: &[u32]| {
            let mut b = vec![0u8; len];
            for (i, w) in words.iter().enumerate() {
                b[at + 4 * i..at + 4 * i + 4].copy_from_slice(&w.to_le_bytes());
            }
            b
        };
        assert_eq!(magic_key_at(&with(0x40, 0x100, &[mp, max, 0, 480]), mp, max), Some(0x4c));
        assert_eq!(
            magic_key_at(&with(0xf0, 0x100, &[mp, max, 0, 480]), mp, max),
            Some(0xfc),
            "the last room for a value"
        );
        assert_eq!(magic_key_at(&with(0x40, 0x100, &[mp]), mp, max), None, "MP alone");
        assert_eq!(magic_key_at(&with(0x40, 0x100, &[max, mp]), mp, max), None, "the key swapped");
        assert_eq!(magic_key_at(&with(0x42, 0x100, &[mp, max]), mp, max), None, "off the word grid");
        assert_eq!(magic_key_at(&with(0x40, 0x48, &[mp, max]), mp, max), None, "no room for the value");
        assert_eq!(magic_key_at(&[], mp, max), None);
    }

    #[test]
    fn links_magic_record_is_searched_for_without_touching_memory_the_game_has_not() {
        host_sys::fake::reset();
        let (mp, max) = (flag_hash(MAGIC_FLAG), flag_hash(MAGIC_MAX_FLAG));
        let (actor, list) = (0x10_0000u64, 0x11_0000u64);
        let (empty, half, home) = (0x20_0000u64, 0x30_0000u64, 0x40_0000u64);
        host_sys::fake::map(actor, 0x1000);
        host_sys::fake::map(list, COMPONENTS_LIST);
        host_sys::fake::map(empty, MAGIC_SEARCH);
        // (a component whose second page the game has given back: its first page is searched, the rest never read)
        host_sys::fake::map(half, 0x1000);
        host_sys::fake::map(home, MAGIC_SEARCH);
        host_sys::fake::write_u64(actor + game_core::layout::actors::COMPONENTS.offset(), list);
        let record = |at: u64| {
            host_sys::fake::write_u32(at, mp);
            host_sys::fake::write_u32(at + 4, max);
            host_sys::fake::write_u32(at + 0xc, 480);
        };
        record(home + 0x1800);
        // the list: a word that points nowhere mapped, one not on the 8-byte grid, an empty component, the half one, his
        for (i, w) in [0x7700_0000u64, home + 4, empty, half, home].iter().enumerate() {
            host_sys::fake::write_u64(list + 8 * i as u64, *w);
        }
        assert_eq!(
            magic_home_of(actor),
            Some(home + 0x180c),
            "past the words that are no component, on its second page"
        );
        // a record on the half component's first page is found there, before his
        record(half + 0x100);
        assert_eq!(magic_home_of(actor), Some(half + 0x10c));
        // no list
        host_sys::fake::write_u64(actor + game_core::layout::actors::COMPONENTS.offset(), 0);
        assert_eq!(magic_home_of(actor), None);
    }

    #[test]
    fn the_hand_tables_are_the_generated_ones() {
        // (the deny list and the ranges are kept here as consts; the schema's own are generated into the bindings:
        //  the two must say the same)
        let mut deny: Vec<&str> = DENY.to_vec();
        let mut generated: Vec<&str> = crate::bindings::FLAG_DENY.to_vec();
        deny.sort_unstable();
        generated.sort_unstable();
        assert_eq!(deny, generated);
        assert_eq!(RANGES.len(), crate::bindings::FLAG_RANGES.len());
        for g in &crate::bindings::FLAG_RANGES {
            let r = range_of(flag_hash(g.flag)).unwrap_or_else(|| panic!("{} has no range here", g.flag));
            assert_eq!((r.min, r.max, r.max_flag, r.max_field), (g.min, g.max, g.max_flag, g.max_field), "{}", g.flag);
            assert_eq!(Some(r.field), g.field, "{}", g.flag);
        }
    }

    #[test]
    fn a_range_is_found_by_the_hash_a_write_is_made_by() {
        // (a write is made by the flag's hash, so its bounds are the hash's, whatever name the call was given)
        for r in &RANGES {
            assert_eq!(range_of(flag_hash(r.flag)).map(|f| f.flag), Some(r.flag));
        }
        assert!(range_of(flag_hash("PlayerStatus.Mp")).is_none());
        assert_eq!(range_of(flag_hash(LIFE_FLAG)).map(|r| r.min), Some(0), "0 is his defeat");
    }

    #[test]
    fn the_tables_are_the_schemas() {
        assert_eq!(DENY.len(), 4);
        assert!(range_of(flag_hash(LIFE_FLAG)).is_some_and(|r| r.max_flag == Some(MAX_LIFE_FLAG)));
        // the Giant's Wallet holds 1000, and the wallet's own flag bounds the count (#3516)
        let rupees = range_of(flag_hash("PlayerStatus.CurrentRupee")).expect("the rupees have a range");
        assert!(rupees.max >= 1000, "the rupee range stops at {}", rupees.max);
        assert_eq!((rupees.max_flag, rupees.max_field), (None, Some("maxRupees")));
        assert_eq!(kind_bounds("bool"), Some((FlagKind::Bool, 0, 1)));
        assert!(kind_bounds("float").is_none());
    }

    #[test]
    fn a_stopped_mods_queued_writes_are_dropped_and_traced() {
        let mut w = Writes::default();
        let id = ModId::new("a/x");
        let a = WriteAttempt {
            mod_id: id.clone(),
            call: "game.flags.set",
            flag: "F".into(),
            value: 1,
            before: 0,
            status: WriteStatus::Ok,
        };
        w.queue.push(Pending { attempt: a, hash: 1, kind: FlagKind::Bool, first: true, batch: 0, setup: None });
        w.gone(&id);
        assert!(w.queue.is_empty());
        assert_eq!(w.trace[0].status, WriteStatus::Refused(ErrorClass::WriteRefused));
    }
}
