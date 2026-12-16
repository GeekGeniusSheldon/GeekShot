//! The high-fps correctness fixes: the game's per-frame steps kept right under a Frame rate cap above 60, where the
//! frame step is the frame's own time (`frame.seconds`, host/nn_vi.c: 0.5 at 120 fps), and the cloth's time below 60.
//! At a cap of 60 (no frame time given: `frame.seconds` is 0, "not timed") every rule returns what the game computed,
//! so nothing changes.
//!
//! - **The sound manager's job** (f_80435300, its phase in w2): phase 0 hands the game step to the sound engine, whose
//!   fade and delay timers and parameter ramps count updates of at least one whole step. Fed less, some sounds are not
//!   released when an area unloads, the voices in use climb until the game's voice budget is full, and new sounds
//!   (sword, voices), then the area music, stop until a restart. Above 60 fps the job runs at 60 Hz: phase 0 adds the
//!   step to a remainder and runs once a whole step has built up, with a step of 1, keeping the rest; the job's other
//!   phases follow that frame's choice. A step of 1 or more runs as the game has it and keeps the remainder (around
//!   60 fps steps of 0.98 and 1.02 alternate, and the 0.98 that did not run comes back as a whole step later). A step of
//!   0 or less (or NaN), and every phase at a cap of 60, run as the game has them, and clear the remainder. (After
//!   zortos293/Lichii PR #1289 by auz466, GPL-3.0: the same gate as a code patch for the emulator.)
//!   A whole step is a 60th of real time: while Fast-forward is held (#2800, the timed step scaled by its multiplier,
//!   1.5 to 4) it is that many game steps, so the gate still runs the job at 60 Hz and hands it the multiplier as its
//!   step. Counted in game steps, a held 4x at a cap of 240 made each frame's step about 1 and the job ran on every
//!   frame (600 of 600): Goron City and the trail left 3D sound effects started for good, 24 or more of the about 40
//!   voices within minutes, and Link's sounds went silent until a restart (bug report "Link goes silent after Fast
//!   forward"). At a cap of 60 the same Fast-forward gives a step of 4 at 60 Hz, and nothing is left started: there the
//!   multiplier is 1 and the job runs as without it. The multiplier is the one the frame's step was made with
//!   (`video::timed_step_multiplier`), phase 0 takes it once a frame and the job's feeds use that snapshot. The
//!   remainder is kept in 60ths of real time, so letting go of Fast-forward keeps the 60 Hz cadence, and the game time
//!   it was built of at the old multiplier is handed with the next run ([`SoundFeed`]).
//!   On a frame the gate holds, phase 0 still runs, with a step of 0 ([`sound_job_step_rule`]), and phases 1 and 2 stay
//!   held: a sound event the game queues for one frame is taken by phase 0's run of that frame, and held it was lost. At
//!   144 fps the Lens of Truth's on and off sounds (xlink's GlassTruth_On and GlassTruth_Off, queued on the game thread)
//!   were often missing; with phase 0 run on every frame none of about 20 toggles was. Phase 0's second half
//!   (f_80435860) calls its modules in two loops (vt+0x28, then vt+0x30), then the sound system's update; an in-game run
//!   that skipped both loops on held frames still lost the sounds. On a held frame only the one-frame cues' module
//!   (`event_cue_vtable`, its vt+0x30 f_80ac6780 starts the Lens's cues) is called ([`sound_module_held_rule`], the
//!   sites sound.moduleUpdate and sound.moduleUpdateLate jumping past the others' calls). The sound system's update
//!   (f_8012f9c0, xlink's) runs its property triggers and takes the commands the game queued for it (f_80130600 with
//!   0), and skips its flush and the engine's calls ([`on_sound_system_held`], the site sound.systemHeld). The jump
//!   supplies the epilogue with the count minus one so its add and store keep the count as it was. The rest of
//!   f_80435860 after the update is skipped ([`sound_system_held_rule`], the site sound.systemUpdate). Skipping the
//!   whole update left the commands to the next run, up to two frames later at 144 fps: the Goron City idol's drag
//!   sound played for two or three pulls and never again (the queue, 512 long, held 96 at most; taken on every frame,
//!   the drag kept its sound).
//!   Everything else stays at 60 Hz, as with the job held: the music manager (below), whose clock and change flags
//!   count the job's runs, the song playbacks' note module (f_806aa3b0, below), whose note flag the song cue counts by
//!   them, and the sound system's update's timed part, which counts its own calls and hands work to the audio thread.
//!   The whole update on every frame (about 220 times a second at a cap of 240) left its finished voices started for
//!   good within a minute or two, and no new sound effect or voice played, then no new music.
//! - **The music manager** (game::Bgm, its update f_83373400) runs inside that job, so at 60 Hz too, but reads the frame
//!   step and seconds from the game's time object itself (+16 and +24): held to 60 Hz and handed the frame's own time,
//!   its clock ran at 60 / fps of the real one. Its loads go through [`sound_step`] and [`sound_seconds`]: while the
//!   gate holds the job, a whole step and that step's seconds. It also reads a byte of change flags the battle manager
//!   sets for one game frame (bit 5 the battle music's name changed, bit 1 its distance volume, bits 2 and 6 two more,
//!   6 running a count down). Held to 60 Hz it saw only the frames it ran: at 120 fps the end of a fight was lost half
//!   the time. On a frame the gate holds the job, the byte is ORed into a latch; the update's next run reads its flags
//!   with them. (Shortcut: one bit set on two held frames between runs is handled once.)
//! - **The physics solver's steps** (f_838ceb80, f_838cfc10): the game sets them to
//!   `(int)(step * steps a 60 fps frame + 0.001)`; a step under 1 cuts that short, and the count wanders from frame to
//!   frame, so a moving platform (the stone one under the spikes in the Deku Tree) slides out from under Link. While
//!   the step is under 1 the count is rounded up instead (give or take 10%, the frame time's jitter), at least 1 and
//!   never under the game's.
//! - **A horse's jump** (f_82c59eb0, s10 its step): above 60 fps every step is under 1, which the state machine takes
//!   for slow motion, so the blend into the jump hardly started and Epona galloped through the fence while her body
//!   went over it. The step is compared with this frame's own step instead: a step that is the whole frame's is not
//!   slow motion.
//! - **A moving floor's carry** (f_80159dc0, f_8015d490, f_838baa40): above 1/dt of 100 the modules carry a character by
//!   a tenth of the floor's velocity (slow time at 60 fps); above 100 fps every frame is under 10 ms, and on the
//!   Shadow Temple's barge Link slid to its back. Above a cap of 60, on a short frame, 1/dt times the frame's step is
//!   tested instead (the game's test as it would be at 60 fps).
//! - **A driven body's target** (f_804f5030): while Link pulls himself up a ledge his animation drives his body to a
//!   target each update; above 60 fps Havok's solve delivers only part of each move and the shortfall is never made
//!   up. Link's driven body is given last update's target plus this frame's move instead, at most three moves more.
//! - **A jump's takeoff** (f_80b97d10's speed, handed to Havok by f_804f5030): on a backflip the next update asks for no
//!   vertical speed, so the body rises by one step of the takeoff speed only (6.4 cm at 60 fps, 4.2 at 94), met a
//!   slope and took off twice. A body handed the takeoff's speed on its own update is watched for one update; when the
//!   game then asks it for no vertical speed, that update gets the rest of a 60 fps step's rise.
//! - **The cloth's time below 60 fps** (f_81b3aa48): the cloth steps a 60th a frame whatever the frame, so at 18 fps
//!   Link's cap swings far out. While the frame step is over 1 the step context's time is multiplied by it.
//! - **The cloth above 60 fps** (f_81b3aa48's time, f_81b47080's solve job; `HOS_FPS_CLOTH_60`): each solve steps
//!   the time the setup gives it, a 60th in the game, so above 60 fps solving every frame advanced the cloth faster than
//!   real time (hair and clothing swaying too much in cutscenes at ~130 fps, #2987). By default (delta time) every
//!   frame solves, and while the step is under 1 the setup's time is multiplied by it too: the cloth moves every frame,
//!   at the console's speed. `HOS_FPS_CLOTH_60=1` (cfw34683's PR 3122, after enum's PR 1628) keeps each solve a 60th
//!   and solves only on a frame whose game clock has crossed a whole 60th, every job of one frame making the same
//!   choice: cheaper (at 240 fps one solve where delta time makes four), but a held frame skips only the simulate
//!   operator while skinning and bone deform still run, so hair and garb jitter while Link moves (#3160; PR 3206 turned
//!   it off).
//! - **A song's notes** (f_832b2af0, f_832b2dc0): the playback goes on a note when the sound engine's note flag is set,
//!   which it writes once a sound job's run. Above 60 fps the playback read it set two or three times a run and the
//!   notes came two or three at a time; a set flag read again before the job has run again is the same note.
//! - **Navi's turn** (f_808b5ff0): each frame her level heading is turned by the step's part, then projected onto the
//!   plane of her up vector, banked while she turns, which swings it a fixed angle a frame. At 144 fps (not yet at 120) the swing
//!   outweighs the turn: she never comes within the 5 degrees that end it, and events that wait for her (a small chest's
//!   award) run to their 6-second limit. The swing is scaled by the step.
//! - **The follow camera's centering** (f_80644c80, its state 3; camera.followSpeed): the camera turns behind a running
//!   Link at a speed whose target is made from how far Link moved since the camera's last update, not divided by the
//!   step, while the eases of that speed and of the yaw are scaled by it: at 120 fps the move and the target are half a
//!   60 fps frame's, and the camera turned behind Link at half the speed (24 degrees a second against 49, measured).
//!   While the step is under 1 the distance is divided by it; under 60 fps (a step over 1) the game's is kept.
//! - **The saved steering rate** (steer.rate*): the game's multiply, or a divide while the step is under 1.
//!
//! `HOS_FPS_LOG` (off unless set on, the switches' rule): what they do, every 600 calls.
//!
//! The sites' callbacks run on the game's job workers, at high rates: nothing here allocates on their paths, and
//! state shared between them is atomics, the few rules that read and write several words at once taking a
//! [`SpinCell`] for a handful of loads and stores (the C's SRW locks).
//!
//! This module also holds what every core fix shares: the switches' rule ([`switch_on`]), [`SpinCell`] and
//! [`MovieTime`].

use std::sync::OnceLock;
use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU32, AtomicU64, Ordering};

use game_sites::{SiteCx, SiteFn, ValueId, rules};
use guest::GuestCtx;

use crate::layout::fixes::high_fps as layout;
use crate::locations::Location;
use crate::mem;

// ---- shared by the core fixes ----

/// Whether a switch's text means off, by the switches' one rule (gpu/vk/compat/longshot_env.h `env_value_off`): empty
/// once spaces and tabs are trimmed (and line ends at its end), or `0`, `false`, `off`, `no` in any case.
#[must_use]
pub(crate) fn value_off(v: &str) -> bool {
    let t = v.trim_start_matches([' ', '\t']).trim_end_matches([' ', '\t', '\r', '\n']);
    t.is_empty() || ["0", "false", "off", "no"].iter().any(|w| t.eq_ignore_ascii_case(w))
}

/// A switch that is on when set to anything but off (`env_on`).
#[must_use]
pub(crate) fn switch_on(name: &str) -> bool {
    host_sys::paths::switch(name).is_some_and(|v| !value_off(&v))
}

/// A switch that is `default` while unset, else on unless off (`env_on_or`).
#[must_use]
pub(crate) fn switch_on_or(name: &str, default: bool) -> bool {
    host_sys::paths::switch(name).map_or(default, |v| !value_off(&v))
}

/// A number as the C's `%#llx` writes it: `0` for zero, `0x...` otherwise.
#[must_use]
pub(crate) fn hex(v: u64) -> String {
    if v == 0 { "0".to_owned() } else { format!("{v:#x}") }
}

/// A few words of state that a rule reads and writes together from the game's threads: each a [`u64`], all of them
/// zero at first, taken whole for a handful of loads and stores (a spin on one flag, then a yield; never across a call
/// into the game). It never allocates, and holds no data outside atomics.
pub(crate) struct SpinCell<const N: usize> {
    lock: AtomicBool,
    words: [AtomicU64; N],
}

impl<const N: usize> SpinCell<N> {
    /// Every word 0.
    pub(crate) const fn new() -> Self {
        Self { lock: AtomicBool::new(false), words: [const { AtomicU64::new(0) }; N] }
    }

    /// Runs `f` over the words, alone.
    pub(crate) fn with<R>(&self, f: impl FnOnce(&mut [u64; N]) -> R) -> R {
        let mut spins = 0u32;
        while self.lock.compare_exchange_weak(false, true, Ordering::Acquire, Ordering::Relaxed).is_err() {
            spins = spins.saturating_add(1);
            if spins < 64 {
                core::hint::spin_loop();
            } else {
                std::thread::yield_now();
            }
        }
        let mut w = [0u64; N];
        for (v, a) in w.iter_mut().zip(&self.words) {
            *v = a.load(Ordering::Relaxed);
        }
        let r = f(&mut w);
        for (a, v) in self.words.iter().zip(w) {
            a.store(v, Ordering::Relaxed);
        }
        self.lock.store(false, Ordering::Release);
        r
    }
}

/// A clock for the core's time-based choices that follows an input recording: the wall's, or the game clock's while a
/// recording is recorded or played, so a choice falls on the same frame of a replay as of its recording
/// (host/input_movie.h `HosMovieTime`). It never goes back, and goes on from its last value when it changes clocks.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub(crate) struct MovieTime {
    /// The last value was the game clock's.
    game: bool,
    /// Added to the clock to go on from `last`, in ns.
    offset: i64,
    /// The last value, in ns.
    last: i64,
}

impl MovieTime {
    /// The time now from a clock's `raw` value, in ns (`movie_time_step`).
    pub(crate) fn step(&mut self, game: bool, raw: i64) -> i64 {
        if game != self.game {
            self.offset = if self.last != 0 { self.last - raw } else { 0 };
            self.game = game;
        }
        let v = (raw + self.offset).max(self.last);
        self.last = v;
        v
    }

    /// The time now, given the wall clock (`hos_input_movie_time`): the game clock in 60ths while an input recording
    /// is recorded or played (`host_sys::movie::clock`), else the wall's.
    pub(crate) fn now(&mut self, wall_ns: i64) -> i64 {
        match host_sys::movie::clock().filter(|c| *c >= 0.0) {
            // (the clock in 60ths, as nanoseconds; the C's cast)
            #[allow(clippy::cast_possible_truncation, reason = "a game clock in 60ths is far below 2^63 ns")]
            Some(c) => self.step(true, (c * (1e9 / 60.0)) as i64),
            None => self.step(false, wall_ns),
        }
    }

    /// Its three words, for a [`SpinCell`].
    pub(crate) fn to_words(self) -> [u64; 3] {
        [u64::from(self.game), self.offset as u64, self.last as u64]
    }

    /// From its three words.
    pub(crate) fn from_words(w: [u64; 3]) -> Self {
        Self { game: w[0] != 0, offset: w[1] as i64, last: w[2] as i64 }
    }
}

// ---- what the fixes read: the frame's time ----

fn value(cell: &'static OnceLock<Option<ValueId>>, name: &str) -> u64 {
    cell.get_or_init(|| ValueId::by_name(name)).map_or(0, rules::value)
}

/// Whether the frame's own time is given (a cap above 60): `frame.seconds` (host/nn_vi.c `hos_frame_seconds_bits`)
/// is not 0.
#[must_use]
pub fn timed() -> bool {
    static ID: OnceLock<Option<ValueId>> = OnceLock::new();
    value(&ID, "frame.seconds") != 0
}

/// f_80706be0's object (`frame.stepObject`, host/nn_vi.c `hos_step_probe`), 0 while none.
fn step_object() -> u64 {
    static ID: OnceLock<Option<ValueId>> = OnceLock::new();
    value(&ID, "frame.stepObject")
}

/// This frame's step from the game's time object (its pointer at the named location `time.slot`), as a float's
/// bits; `None` when it cannot be read.
fn frame_step_bits() -> Option<u32> {
    let object = mem::read_ptr(Location::time_slot.addr(), 0)?;
    let time = mem::read_ptr(object, 0)?;
    layout::TIME_STEP.read(time)
}

/// The cloth's clock word (the game's frame step, the float f_83b6ea90 writes; the named location `cloth.clock`).
fn cloth_clock_bits() -> u32 {
    mem::read::<u32>(Location::cloth_clock.addr(), 0).unwrap_or(0)
}

fn fps_log() -> bool {
    static ON: OnceLock<bool> = OnceLock::new();
    *ON.get_or_init(|| switch_on("HOS_FPS_LOG"))
}

fn bits(f: f32) -> u32 {
    f.to_bits()
}

fn float(b: u32) -> f32 {
    f32::from_bits(b)
}

// ---- the rules, as pure functions ----

/// The sound job's gate: the remainder of the steps added up since the job last ran (under 1), and phase 0's choice,
/// for the other phases of the same frame.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct SoundGate {
    /// The steps added up since the job last ran.
    pub part: f32,
    /// Phase 0's choice.
    pub run: bool,
}

impl Default for SoundGate {
    /// Every phase runs until a phase 0 has chosen.
    fn default() -> Self {
        Self { part: 0.0, run: true }
    }
}

impl SoundGate {
    fn from_word(w: u64) -> Self {
        // (the run bit stored inverted, so a word of 0 is the gate's start)
        Self { part: float(w as u32), run: w >> 32 & 1 == 0 }
    }

    fn to_word(self) -> u64 {
        u64::from(bits(self.part)) | u64::from(!self.run) << 32
    }
}

/// What the gate hands the sound engine and the music manager (`sound`'s FEED word): the game steps owed beyond the next
/// run's multiplier, for a remainder built at another one, and the multiplier phase 0 last saw. `handed`, not kept: the
/// steps this frame's run hands over, phase 0's snapshot for the job's feeds.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct SoundFeed {
    /// Game steps owed beyond the next run's multiplier.
    pub owed: f32,
    /// The multiplier phase 0 last saw (0 before any).
    pub whole: f32,
    /// The steps a run hands over this frame.
    pub handed: f32,
}

impl Default for SoundFeed {
    fn default() -> Self {
        Self { owed: 0.0, whole: 0.0, handed: 1.0 }
    }
}

impl SoundFeed {
    fn from_word(w: u64) -> Self {
        Self { owed: float(w as u32), whole: float((w >> 32) as u32), handed: 1.0 }
    }

    fn to_word(self) -> u64 {
        u64::from(bits(self.owed)) | u64::from(bits(self.whole)) << 32
    }
}

/// Whether the step is a part of a frame: the only case the gate and the feed change.
#[must_use]
pub fn sound_partial(step: f32, timed: bool) -> bool {
    sound_partial_ff(step, timed, 1.0)
}

/// [`sound_partial`] with `whole` the game steps of a 60th of real time (Fast-forward's multiplier, 1 when not held).
#[must_use]
pub fn sound_partial_ff(step: f32, timed: bool, whole: f32) -> bool {
    timed && step > 0.0 && step < whole
}

/// The sound job's gate for one phase (`game_sound_gate`): `true` runs the job now, `false` returns from it at once.
pub fn sound_gate_step(g: &mut SoundGate, phase: u32, step: f32, timed: bool) -> bool {
    sound_gate_step_ff(g, &mut SoundFeed::default(), phase, step, timed, 1.0)
}

/// [`sound_gate_step`] with `whole` the game steps of a 60th of real time (the multiplier the frame's step was made
/// with, 1 when Fast-forward is not held and at the 60 cap): the job runs once a 60th of real time has built up, at
/// 60 Hz whatever the multiplier. The remainder is kept in 60ths of real time (`g.part`), so a change of multiplier
/// keeps the cadence: counted in game steps, 3 of 4 left at 4x ran the job on four frames running once it was let go.
/// The game time the remainder was built of at the old multiplier is owed to the next run (`feed`), which hands
/// what it covers and what is owed ([`SoundFeed::handed`]): `whole` on a run of partial steps, the frame's own step on
/// a full one (a 60th of real time or more). The first full frame after a change of multiplier hands everything still
/// pending, what is owed and the remainder, so none waits for a run of partial steps that may never come (F7: three 4x
/// frames and a full 1x frame hand 4, the 3 pending and its own 1). With one multiplier throughout every run hands
/// what it did before, `whole` or the frame's step, bit for bit, and a full frame keeps the remainder as on main.
pub fn sound_gate_step_ff(
    g: &mut SoundGate,
    feed: &mut SoundFeed,
    phase: u32,
    step: f32,
    timed: bool,
    whole: f32,
) -> bool {
    let whole = if whole.is_finite() && whole >= 1.0 { whole } else { 1.0 };
    if !timed {
        // (a cap of 60: every phase of every frame, whatever came before)
        *g = SoundGate::default();
        *feed = SoundFeed::default();
        return true;
    }
    if phase != 0 {
        return g.run;
    }
    if step.is_nan() || step <= 0.0 {
        // (0, below 0, NaN: as the game has it)
        *g = SoundGate::default();
        *feed = SoundFeed::default();
        return true;
    }
    if feed.whole > 0.0 && feed.whole != whole {
        // (taken up or let go: the remainder's real time stays; the game time it was built of is owed)
        feed.owed += g.part * (feed.whole - whole);
    }
    feed.whole = whole;
    feed.handed = whole;
    let real = step / whole;
    if real >= 1.0 {
        // (a 60th of real time or more: runs with its own step, the remainder kept for the next partial ones; after a
        //  change of multiplier (something owed) with everything pending too, the remainder's game time included)
        g.run = true;
        let pending = if feed.owed == 0.0 { 0.0 } else { feed.owed + g.part * whole };
        if feed.owed != 0.0 {
            g.part = 0.0;
        }
        feed.handed = (step + pending).max(0.0);
        feed.owed = 0.0;
        return true;
    }
    g.part += real;
    g.run = g.part >= 1.0;
    if g.run {
        g.part -= 1.0;
        feed.handed = (whole + feed.owed).max(0.0);
        feed.owed = 0.0;
    }
    g.run
}

/// The step phase 0 hands to the sound engine (a float's bits): a whole one while the gate holds the job to whole
/// steps (`game_sound_step`).
#[must_use]
pub fn sound_step_rule(step_bits: u32, timed: bool) -> u32 {
    sound_step_rule_ff(step_bits, timed, plain_handed(step_bits, timed))
}

/// What a run hands with one multiplier of 1 (the plain rules): a whole step for a partial frame, else the frame's own.
fn plain_handed(step_bits: u32, timed: bool) -> f32 {
    if sound_partial(float(step_bits), timed) { 1.0 } else { float(step_bits) }
}

/// [`sound_step_rule`] with `handed` the steps the gate's run hands over ([`SoundFeed::handed`]): a timed frame's run
/// is handed them, a frame that is not timed its own step.
#[must_use]
pub fn sound_step_rule_ff(step_bits: u32, timed: bool, handed: f32) -> u32 {
    if timed { bits(handed) } else { step_bits }
}

/// Whether the job's phase runs, after the gate's choice: phase 0 on every frame, the others on the job's runs.
#[must_use]
pub fn sound_phase_runs(run: bool, phase: u32) -> bool {
    phase == 0 || run
}

/// The step phase 0 hands to the sound engine (a float's bits): 0 on a frame the gate held, else
/// [`sound_step_rule`]'s.
#[must_use]
pub fn sound_job_step_rule(step_bits: u32, held: bool, timed: bool) -> u32 {
    sound_job_step_rule_ff(step_bits, held, timed, plain_handed(step_bits, timed))
}

/// [`sound_job_step_rule`] with `handed` the run's steps.
#[must_use]
pub fn sound_job_step_rule_ff(step_bits: u32, held: bool, timed: bool, handed: f32) -> u32 {
    if held { 0 } else { sound_step_rule_ff(step_bits, timed, handed) }
}

/// Whether phase 0 skips its call of the module whose vtable is `vtable`: on a frame the gate held, every module but the
/// one-frame cues' (which takes a cue the game queued for that frame alone; the music manager and the song playbacks'
/// note module, which count the job's runs, are skipped with the rest).
///
/// A build whose table does not name the cues' class holds no module back. The rule needs to tell the one module it must
/// never hold from all the others, and with no class named it cannot tell them apart, so the gate leaves the modules to
/// run on every frame: less held back than the fix intends, and nothing lost that the fix was meant to win back.
#[must_use]
pub fn sound_module_held_rule(vtable: u64, held: bool) -> bool {
    let cues = layout::event_cue_vtable();
    held && cues != 0 && vtable != cues
}

/// Whether phase 0 skips the rest of f_80435860 after the sound system's update (the engine's calls, a third module
/// loop): on a frame the gate held.
#[must_use]
pub fn sound_system_held_rule(held: bool) -> bool {
    held
}

/// The frame's seconds the music manager reads beside the step: a whole step's while the gate holds the job (the
/// seconds over the step; the game's own base, 60 or the half-rate mode's 30, stays in it) (`game_sound_seconds`).
#[must_use]
pub fn sound_seconds_rule(seconds_bits: u32, step_bits: u32, timed: bool) -> u32 {
    sound_seconds_rule_ff(seconds_bits, step_bits, timed, plain_handed(step_bits, timed))
}

/// [`sound_seconds_rule`] with `handed` the run's steps: the seconds of those steps (the frame's own seconds when it
/// hands its own step).
#[must_use]
pub fn sound_seconds_rule_ff(seconds_bits: u32, step_bits: u32, timed: bool, handed: f32) -> u32 {
    if !timed || bits(handed) == step_bits {
        seconds_bits
    } else {
        bits(float(seconds_bits) / float(step_bits) * handed)
    }
}

/// The solver's steps (`game_solver_steps`): `game` the game's own count, `scaled_bits` the float it cut (frame step
/// x the steps of a 60 fps frame + 0.001), `per_frame_bits` the steps of a 60 fps frame.
#[must_use]
pub fn solver_steps_rule(game: i32, scaled_bits: u32, per_frame_bits: u32, timed: bool) -> i32 {
    let scaled = float(scaled_bits) - 0.001;
    let per_frame = float(per_frame_bits);
    if !timed || !(scaled > 0.0 && per_frame > 0.0 && scaled < per_frame) || per_frame > 1000.0 {
        return game;
    }
    // (scaled is under per_frame, at most 1000: the cast is exact)
    #[allow(clippy::cast_possible_truncation, reason = "a value between 0 and 1000")]
    let steps = ((scaled - 0.1).ceil() as i32).max(1);
    steps.max(game)
}

/// A horse's jump (`game_horse_whole_step`): `true` when f_82c59eb0's step is under 1 only because the frame is short,
/// so its branch for steps under 1 (slow motion) is skipped; `false` when the game's own test decides. `frame_step_bits`
/// is this frame's step (0 when there is none). The step is the frame's own when within 0.1% of it.
#[must_use]
pub fn horse_whole_step_rule(step_bits: u32, frame_step_bits: u32, timed: bool) -> bool {
    let (step, frame) = (float(step_bits), float(frame_step_bits));
    if !timed || !(frame > 0.0 && frame < 1.0 && step > 0.0) {
        return false;
    }
    step >= frame * 0.999
}

/// A moving floor's carry (`game_floor_carry_slow`): `true` when the modules' slow-time test stands (asked once the
/// game's, 1/dt over 100, held), `false` when the frame is short and not slow, so the floor carries in full. On a frame
/// of a 60 fps one or longer 1/dt times the step is at least 1/dt: the game's verdict.
#[must_use]
pub fn floor_carry_slow_rule(inv_dt_bits: u32, frame_step_bits: u32, timed: bool) -> bool {
    let (inv_dt, step) = (float(inv_dt_bits), float(frame_step_bits));
    if !timed || step.is_nan() || step <= 0.0 {
        return true;
    }
    inv_dt * step > 100.0
}

/// Whether a body's vertical speed on a jump's takeoff update is the takeoff's (`game_takeoff_match`): upward and within
/// 2% of the jump's, on a frame under a 60 fps one.
#[must_use]
pub fn takeoff_match(vy: f32, jump: f32, step: f32) -> bool {
    if !(step > 0.0 && step < 1.0 && jump > 0.5 && jump < 1000.0 && vy > 0.0) {
        return false;
    }
    (vy - jump).abs() <= 0.02 * jump
}

/// A body's vertical speed on the update after a jump's takeoff (`game_takeoff_rest_speed`): `vy` now, `vy0` and
/// `step0` the takeoff update's speed and step, `step` this frame's. When the game asks for no vertical speed now (at
/// most 10% of `vy0` either way: a backflip's fall starts from rest), the rest of the takeoff's 60 fps step,
/// `vy0 (1 - step0) / 60` m, over this frame's time, `step / 60` s, is added. A body still rising is left as it is.
#[must_use]
pub fn takeoff_rest_speed(vy: f32, vy0: f32, step0: f32, step: f32) -> f32 {
    if !(step0 > 0.0 && step0 < 1.0) || !(step > 0.0 && step < 4.0) || !(vy0 > 0.5 && vy0 < 1000.0) {
        return vy;
    }
    // (vy0 is finite here: only a NaN vy fails both tests)
    if vy.is_nan() || vy.abs() > 0.1 * vy0 {
        return vy;
    }
    vy + vy0 * (1.0 - step0) / step
}

/// The heading Navi turns by (f_808b5ff0), before the game projects it onto the plane of her up vector: `heading` her
/// level heading, already turned by this frame's part, `up` her up vector, banked while she turns. The projection of a
/// level heading onto a banked plane swings it to the side (2.4 degrees in the orientation she was seen stuck in), and
/// the game makes it once a frame whatever the step: at 60 fps the turn outweighs it, at 144 (not yet at 120) the turn,
/// scaled by the step, no longer does, and she hangs banked short of her target until the event's 360-frame limit. On a
/// frame under a 60 fps one the heading returned is in up's plane already (the game's projection keeps it) and has swung
/// by the step's part only; `None` when the game's own is to be used.
#[must_use]
pub fn navi_heading_rule(heading: [f32; 3], up: [f32; 3], step: f32, timed: bool) -> Option<[f32; 3]> {
    if !timed || !(step > 0.0 && step < 1.0) || !heading.iter().chain(&up).all(|v| v.is_finite()) {
        return None;
    }
    // (a plane near the vertical has no heading of its own; Navi's up is a bank from straight up)
    if up[1] < 0.1 {
        return None;
    }
    let dot: f32 = heading.iter().zip(&up).map(|(h, u)| h * u).sum();
    let swung = [heading[0] - up[0] * dot, heading[2] - up[2] * dot];
    if heading[0].hypot(heading[2]) < 1e-3 || swung[0].hypot(swung[1]) < 1e-3 {
        return None;
    }
    let from = heading[0].atan2(heading[2]);
    let mut swing = swung[0].atan2(swung[1]) - from;
    if swing > std::f32::consts::PI {
        swing -= std::f32::consts::TAU;
    } else if swing < -std::f32::consts::PI {
        swing += std::f32::consts::TAU;
    }
    let (sin, cos) = (from + swing * step).sin_cos();
    // (the direction of that heading that lies in up's plane)
    let rise = -(up[0] * sin + up[2] * cos) / up[1];
    let level = 1.0 / rise.hypot(1.0);
    Some([sin * level, rise * level, cos * level])
}

/// The distance the follow camera's target speed is made from (f_80644c80, its state 3), as a float's bits: `dist_bits`
/// the game's, how far Link moved since the camera's last update (its horizontal distance from the last update's
/// position), `step` the frame's. The game makes that speed from the distance over a parameter, capped at 1, but does
/// not divide it by the step, so a short frame's move halves the speed the camera turns behind Link by at 120 fps. On a
/// frame under a 60 fps one the distance returned is a 60 fps frame's move; the game's own otherwise.
#[must_use]
pub fn follow_distance_rule(dist_bits: u32, step: f32, timed: bool) -> u32 {
    let dist = float(dist_bits);
    if !timed || !(step > 0.0 && step < 1.0) || !dist.is_finite() {
        return dist_bits;
    }
    bits(dist / step)
}

/// A driven body's last target given, the game's then, its body and Link's update count then.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct DriveCarry {
    /// The last target given.
    pub target: [f32; 3],
    /// The game's target then.
    pub game: [f32; 3],
    /// The body (its guest address).
    pub body: u64,
    /// Link's update count then.
    pub update: u32,
    /// A target is held.
    pub held: bool,
}

fn same_bits(a: &[f32; 3], b: &[f32; 3]) -> bool {
    a.iter().zip(b).all(|(x, y)| x.to_bits() == y.to_bits())
}

impl DriveCarry {
    fn to_words(self) -> [u64; 5] {
        let p = |a: f32, b: f32| u64::from(bits(a)) | u64::from(bits(b)) << 32;
        [
            p(self.target[0], self.target[1]),
            p(self.target[2], self.game[0]),
            p(self.game[1], self.game[2]),
            self.body,
            u64::from(self.update) | u64::from(self.held) << 32,
        ]
    }

    fn from_words(w: &[u64]) -> Self {
        let lo = |v: u64| float(v as u32);
        let hi = |v: u64| float((v >> 32) as u32);
        Self {
            target: [lo(w[0]), hi(w[0]), lo(w[1])],
            game: [hi(w[1]), lo(w[2]), hi(w[2])],
            body: w[3],
            update: w[4] as u32,
            held: w[4] >> 32 & 1 != 0,
        }
    }
}

/// A driven body's target with last update's shortfall carried (`game_drive_carry`). `body` the body; `update` Link's
/// update count now; `driven`: Link's body driven to a target above a 60 fps cap on a frame under a 60 fps one
/// (`false`: the game's target is left as it is, and the next driven call comes after a gap); `at` the body's position
/// now; `target` the game's (the position plus this frame's move), changed in place.
///
/// - A carry needs the same body and its last driven call in this update or the one before: a climb starts from the
///   game's own target. The count only finds gaps: a wrong count drops a carry, it never holds a target back.
/// - A target bit for bit the game's last (the body update run again before the physics) or the last one given (not
///   renewed) gets the last target given, so nothing is carried twice.
/// - The carry is at most three of this frame's moves, so a body the physics held back (a wall) is not flung when it
///   frees.
pub fn drive_carry(st: &mut DriveCarry, body: u64, update: u32, driven: bool, at: [f32; 3], target: &mut [f32; 3]) {
    let finite = |v: f32| !v.is_nan() && v.abs() <= 1e30;
    if !driven || !target.iter().chain(&at).all(|&v| finite(v)) {
        // (st.update stays behind: the next driven call is a gap)
        return;
    }
    let same = st.held && st.body == body && update.wrapping_sub(st.update) <= 1;
    st.update = update;
    if same && (same_bits(&st.game, target) || same_bits(&st.target, target)) {
        // (run again, or not renewed: the target given)
        *target = st.target;
        return;
    }
    st.game = *target;
    if same {
        let mut carry = [0f32; 3];
        let (mut carried, mut moved) = (0f32, 0f32);
        for i in 0..3 {
            carry[i] = st.target[i] - at[i];
            carried += carry[i] * carry[i];
            moved += (target[i] - at[i]) * (target[i] - at[i]);
        }
        // (at most three moves)
        let scale = if carried > 9.0 * moved { 3.0 * (moved / carried).sqrt() } else { 1.0 };
        if carried > 0.0 {
            for i in 0..3 {
                target[i] += carry[i] * scale;
            }
        }
    }
    st.target = *target;
    st.body = body;
    st.held = true;
}

/// The cloth's time (`game_cloth_seconds`): the step context's time, times the game's frame step (floats' bits). Below
/// 60 fps (a step over 1, at most 8: the host's longest step is 4) always; with `fine` (delta time, a cap above 60) a
/// step under 1 too, so a frame of half a 60th steps the cloth a 120th. Havok's cloth takes a time that changes from
/// one frame to the next: when its substep's length changes it rescales each particle's previous position, keeping its
/// velocity, and works its damping out again for the new length. A step of 1, or not a number, 0 or below, or over 8,
/// keeps the game's.
#[must_use]
pub fn cloth_seconds_rule(seconds_bits: u32, step_bits: u32, fine: bool) -> u32 {
    let step = float(step_bits);
    let scaled = (step > 1.0 && step <= 8.0) || (fine && step > 0.0 && step < 1.0);
    if !scaled {
        return seconds_bits;
    }
    bits(float(seconds_bits) * step)
}

/// `HOS_FPS_CLOTH_60=1` (by the switches' rule), read once: the cloth solved at most 60 times a second above a cap of
/// 60, each solve a 60th. Off (the default): delta time, every frame solved by the frame's own time.
fn cloth_60() -> bool {
    static ON: OnceLock<bool> = OnceLock::new();
    *ON.get_or_init(|| switch_on("HOS_FPS_CLOTH_60"))
}

/// The cloth's solve gate: the game clock of the last frame seen, that frame's choice, and whether a frame was seen
/// since the gate last stood aside.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ClothGate {
    /// The game clock of the last frame seen, in 60ths.
    pub clock: f64,
    /// That frame's choice, for its other jobs.
    pub solve: bool,
    /// A frame was seen since the gate last stood aside.
    pub have: bool,
}

impl Default for ClothGate {
    fn default() -> Self {
        Self { clock: 0.0, solve: true, have: false }
    }
}

impl ClothGate {
    fn to_words(self) -> [u64; 2] {
        // (the choice stored as "hold", so words of 0 are the gate's start)
        [self.clock.to_bits(), u64::from(self.have) | u64::from(!self.solve) << 1]
    }

    fn from_words(w: &[u64; 2]) -> Self {
        Self { clock: f64::from_bits(w[0]), have: w[1] & 1 != 0, solve: w[1] & 2 == 0 }
    }
}

/// The cloth's solve gate (`game_cloth_gate`): `true` solves the cloth now, `false` holds it this frame. `clock` the
/// game clock in 60ths, `step` the game's frame step, `on` `HOS_FPS_CLOTH_60`, `timed` a cap above 60.
pub fn cloth_gate_step(g: &mut ClothGate, clock: f64, step: f32, on: bool, timed: bool) -> bool {
    if !on || !timed || !(step > 0.0 && step < 1.0) || clock.is_nan() {
        // (as the game has it: every frame)
        g.have = false;
        return true;
    }
    if g.have && clock == g.clock {
        // (another job of the same frame)
        return g.solve;
    }
    let solve = !g.have || clock < g.clock || clock.floor() != g.clock.floor();
    *g = ClothGate { clock, solve, have: true };
    solve
}

/// A song playback's last read of the note flag: the flag then, and the sound job's runs then.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct SongCue {
    /// The flag at the playback's last read.
    pub set: bool,
    /// The sound job's runs then.
    pub runs: u64,
}

/// The note flag a song's playback reads (`game_song_cue`): `set` the game's, `runs` the sound job's runs so far.
/// `true` when the playback goes on a note.
pub fn song_cue_step(s: &mut SongCue, set: bool, runs: u64, timed: bool) -> bool {
    // (read before the job ran again: the same note)
    let again = timed && set && s.set && runs == s.runs;
    *s = SongCue { set, runs };
    set && !again
}

/// Whether the steering rate divides (`0 < step < 1`, its bits tested as the patch did: no float compare).
#[must_use]
pub fn steer_divides(step_bits: u32) -> bool {
    step_bits > 0 && step_bits < bits(1.0)
}

// ---- the state the sites share ----

/// The sound job's state, one [`SpinCell`] as the C's one lock: its words.
mod sound {
    /// The gate ([`super::SoundGate`]'s word).
    pub const GATE: usize = 0;
    /// The guest address of the music manager's change flags, from its last read.
    pub const BGM_AT: usize = 1;
    /// The flags seen on held frames since the update last ran (low byte), and those handed to its run (next byte).
    pub const BGM: usize = 2;
    /// Phase 0's runs, for the song playbacks' note flag.
    pub const JOB_RUNS: usize = 3;
    /// Each playback's last read: the runs then.
    pub const CUE_RUNS: [usize; 2] = [4, 5];
    /// ... and its flag then (bit 0 the first playback, bit 1 the other).
    pub const CUE_SET: usize = 6;
    /// `HOS_FPS_LOG`'s counts: phase 0's calls and runs, the playbacks' reads and flags held.
    pub const CALLS: usize = 7;
    /// ... runs.
    pub const RUNS: usize = 8;
    /// ... reads.
    pub const CUE_READS: usize = 9;
    /// ... held.
    pub const CUE_HELD: usize = 10;
    /// What the gate owes its next run ([`super::SoundFeed`]'s word).
    pub const FEED: usize = 11;
    /// How many words.
    pub const WORDS: usize = 12;
}

static SOUND: SpinCell<{ sound::WORDS }> = SpinCell::new();

/// The gate held the job this frame: phase 0 runs for the sound system alone.
static SOUND_HELD: AtomicBool = AtomicBool::new(false);

/// Phase 0's snapshot for the frame's other phases and the job's feeds, one word: the multiplier it took (low half, 0
/// when the frame was not timed or its step was the game's to keep) and the steps its run hands over (high half), as
/// `f32` bits; 0 before any. The feeds and phases 1 and 2 read it, not the step's switch again (F3).
static SOUND_SNAPSHOT: AtomicU64 = AtomicU64::new(0);

/// [`SOUND_SNAPSHOT`]: (whether the frame was timed, its multiplier, the steps its run hands over).
fn sound_snapshot() -> (bool, f32, f32) {
    let w = SOUND_SNAPSHOT.load(Ordering::Relaxed);
    let whole = float(w as u32);
    if w as u32 == 0 { (false, 1.0, 1.0) } else { (true, whole, float((w >> 32) as u32)) }
}

/// The sound manager's job at its head (f_80435300, `hos_game_sound_gate`): `phase` its w2. `false`: the job returns at
/// once (phases 1 and 2 on a frame the gate holds; phase 0 runs on every frame).
pub fn sound_gate(phase: u32) -> bool {
    if phase != 0 {
        // (phases 1 and 2: phase 0's snapshot of the frame)
        let (t, whole, _) = sound_snapshot();
        return sound_gate_at(phase, 1.0, t, whole);
    }
    let pairs = crate::video::timed_steps();
    let t = pairs[0].0 != 0;
    let step = if t { frame_step_bits().map_or(1.0, float) } else { 1.0 };
    let (_, whole) = if t { step_pair_for(step, pairs) } else { pairs[0] };
    sound_gate_at(phase, step, t, whole)
}

/// Of the last two published steps (the newest first), the one the game's own `step` was made from: the one whose
/// seconds are that step's (a step is the frame's seconds in 60ths), else the newest. Both match only at the same
/// multiplier, where either is right. The game reads its step on its
/// thread, the presents publish on theirs: a present that lands between the two would pair the step with the next
/// frame's multiplier (#3716 F3).
#[must_use]
pub fn step_pair_for(step: f32, pairs: [(u32, f32); 2]) -> (u32, f32) {
    // (two of the same seconds at different multipliers are never published: video::publish_step unties them)
    let made_from = |(seconds, _): (u32, f32)| crate::video::step_made_from(seconds, step);
    if made_from(pairs[0]) || !made_from(pairs[1]) { pairs[0] } else { pairs[1] }
}

/// [`sound_gate`] with the frame's step and whether its time is given.
fn sound_gate_at(phase: u32, step: f32, t: bool, whole: f32) -> bool {
    let log = fps_log();
    let (run, ran) = SOUND.with(|w| {
        let mut g = SoundGate::from_word(w[sound::GATE]);
        let mut feed = SoundFeed::from_word(w[sound::FEED]);
        let run = sound_gate_step_ff(&mut g, &mut feed, phase, step, t, whole);
        w[sound::GATE] = g.to_word();
        w[sound::FEED] = feed.to_word();
        if phase == 0 {
            // (a frame not timed, or a step the game keeps (0, below 0, NaN): its feeds hand the game's own)
            let kept = t && step > 0.0;
            let taken = if kept { u64::from(bits(feed.whole.max(1.0))) } else { 0 };
            SOUND_SNAPSHOT.store(taken | u64::from(bits(feed.handed)) << 32, Ordering::Relaxed);
        }
        SOUND_HELD.store(!g.run, Ordering::Relaxed);
        if !run && w[sound::BGM_AT] != 0 {
            // (what the update would have read now)
            let flags = mem::read::<u8>(w[sound::BGM_AT], 0).unwrap_or(0);
            w[sound::BGM] |= u64::from(flags);
        }
        if run && phase == 0 {
            w[sound::JOB_RUNS] += 1;
        }
        let mut ran = None;
        if phase == 0 && log {
            w[sound::RUNS] += u64::from(run);
            w[sound::CALLS] += 1;
            if w[sound::CALLS] % 600 == 0 {
                ran = Some(w[sound::RUNS]);
                w[sound::RUNS] = 0;
            }
        }
        (run, ran)
    });
    if let Some(ran) = ran {
        let held = if sound_partial_ff(step, t, whole) { ", held to 60 Hz" } else { "" };
        host_sys::log::info(&format!("game: sound job ran {ran} of the last 600 frames (step {:.3}{held})", step));
    }
    sound_phase_runs(run, phase)
}

/// After f_832b7b50 in a song's playback (`hos_game_song_cue`; `site` 0: f_832b2af0, the song just played; 1:
/// f_832b2dc0, the ocarina's other melody playback): `game` its result (bit 0: the note flag is set). Above a cap of
/// 60, bit 0 cleared when the flag was read set before and the sound job has not run since.
#[must_use]
pub fn song_cue(site: usize, game: u64) -> u64 {
    let t = timed();
    let log = t && fps_log();
    let set = game & 1 != 0;
    let k = site & 1;
    let (cue, held) = SOUND.with(|w| {
        let mut s = SongCue { set: w[sound::CUE_SET] >> k & 1 != 0, runs: w[sound::CUE_RUNS[k]] };
        let cue = song_cue_step(&mut s, set, w[sound::JOB_RUNS], t);
        w[sound::CUE_RUNS[k]] = s.runs;
        w[sound::CUE_SET] = (w[sound::CUE_SET] & !(1 << k)) | u64::from(s.set) << k;
        let mut held = None;
        if log {
            w[sound::CUE_HELD] += u64::from(set && !cue);
            w[sound::CUE_READS] += 1;
            if w[sound::CUE_READS] % 600 == 0 {
                held = Some(w[sound::CUE_HELD]);
                w[sound::CUE_HELD] = 0;
            }
        }
        (cue, held)
    });
    if let Some(held) = held {
        host_sys::log::info(&format!(
            "game: a song's playback read its note flag set again before the sound job ran {held} of the last 600 reads"
        ));
    }
    if cue { game } else { game & !1 }
}

/// The step f_80435300's phase 0 hands to the sound engine: 0 on a frame the gate held.
#[must_use]
pub fn sound_job_step(step_bits: u32) -> u32 {
    let (t, _, handed) = sound_snapshot();
    sound_job_step_rule_ff(step_bits, SOUND_HELD.load(Ordering::Relaxed), t, handed)
}

/// Whether phase 0 skips its call of the module whose vtable is `vtable`.
#[must_use]
pub fn sound_module_held(vtable: u64) -> bool {
    sound_module_held_rule(vtable, SOUND_HELD.load(Ordering::Relaxed))
}

/// Whether phase 0 skips what follows the sound system's update (f_80435860 after it).
#[must_use]
pub fn sound_system_held() -> bool {
    sound_system_held_rule(SOUND_HELD.load(Ordering::Relaxed))
}

/// The step the music manager's update f_83373400 reads (`hos_game_sound_step`; it runs only on the job's runs).
#[must_use]
pub fn sound_step(step_bits: u32) -> u32 {
    let (t, _, handed) = sound_snapshot();
    sound_step_rule_ff(step_bits, t, handed)
}

/// The frame's seconds f_83373400 reads, with the step beside it (`hos_game_sound_seconds`).
#[must_use]
pub fn sound_seconds(seconds_bits: u32, step_bits: u32) -> u32 {
    let (t, _, handed) = sound_snapshot();
    sound_seconds_rule_ff(seconds_bits, step_bits, t, handed)
}

/// f_83373400's head (`hos_game_bgm_begin`): the change flags held back since its last run are this run's.
pub fn bgm_begin() {
    SOUND.with(|w| w[sound::BGM] = (w[sound::BGM] & 0xff) << 8);
}

/// f_83373400's reads of the change flags (`hos_game_bgm_flags`; `at` their guest address, `flags` the byte it read):
/// with the ones held back.
#[must_use]
pub fn bgm_flags(at: u64, flags: u64) -> u64 {
    let run = SOUND.with(|w| {
        w[sound::BGM_AT] = at;
        w[sound::BGM] >> 8 & 0xff
    });
    flags | run
}

/// The solver steps of f_838ceb80 / f_838cfc10 (`hos_game_solver_steps`).
#[must_use]
pub fn solver_steps(game: u32, scaled_bits: u32, per_frame_bits: u32) -> u32 {
    static CALLS: AtomicI64 = AtomicI64::new(0);
    let steps = solver_steps_rule(game as i32, scaled_bits, per_frame_bits, timed());
    if fps_log() && CALLS.fetch_add(1, Ordering::Relaxed) % 600 == 0 {
        let per_frame = float(per_frame_bits);
        host_sys::log::info(&format!(
            "game: physics solver steps {steps} (the game's {}: frame step {:.3} x {:.0} steps a 60 fps frame)",
            game as i32,
            f64::from((float(scaled_bits) - 0.001) / per_frame),
            f64::from(per_frame)
        ));
    }
    steps as u32
}

/// f_82c59eb0's test of its step against 1, a horse's jump (`hos_game_horse_whole_step`): `true`, the step is the whole
/// frame's, the branch for steps under 1 is skipped.
#[must_use]
pub fn horse_whole_step(step_bits: u32) -> bool {
    static CALLS: AtomicI64 = AtomicI64::new(0);
    static SKIPPED: AtomicI64 = AtomicI64::new(0);
    let t = timed();
    let frame = if t { frame_step_bits().unwrap_or(0) } else { 0 };
    let whole = horse_whole_step_rule(step_bits, frame, t);
    if fps_log() {
        let s = if whole { SKIPPED.fetch_add(1, Ordering::Relaxed) + 1 } else { SKIPPED.load(Ordering::Relaxed) };
        let n = CALLS.fetch_add(1, Ordering::Relaxed) + 1;
        if n % 600 == 0 {
            host_sys::log::info(&format!(
                "game: a horse's jump blend: the whole-frame step skipped the slow-motion branch {s} of {n} times (step \
                 {:.3}, the frame's {:.3})",
                f64::from(float(step_bits)),
                f64::from(float(frame))
            ));
        }
    }
    whole
}

/// The three modules' slow-time test before they carry a character by a tenth of its floor's velocity
/// (`hos_game_floor_carry_slow`; `inv_dt_bits` the physics' 1/dt, which was over 100): `true`, the tenth (the game's
/// verdict).
#[must_use]
pub fn floor_carry_slow(inv_dt_bits: u32) -> bool {
    static CALLS: AtomicI64 = AtomicI64::new(0);
    static KEPT: AtomicI64 = AtomicI64::new(0);
    let frame = frame_step_bits().unwrap_or(0);
    let slow = floor_carry_slow_rule(inv_dt_bits, frame, timed());
    if fps_log() {
        let k = if slow { KEPT.fetch_add(1, Ordering::Relaxed) + 1 } else { KEPT.load(Ordering::Relaxed) };
        let n = CALLS.fetch_add(1, Ordering::Relaxed) + 1;
        if n % 600 == 0 {
            host_sys::log::info(&format!(
                "game: a moving floor's carry: the slow-time tenth kept {k} of {n} times (1/dt {:.1}, the frame's step \
                 {:.3})",
                f64::from(float(inv_dt_bits)),
                f64::from(float(frame))
            ));
        }
    }
    slow
}

// ---- a jump's takeoff ----

/// The takeoff speed's vertical part (a float's bits).
static JUMP_BITS: AtomicU32 = AtomicU32::new(0);
/// When it was kept (host time; 0: none waiting).
static JUMP_NS: AtomicI64 = AtomicI64::new(0);
/// The takeoffs so far: a body is watched once a takeoff.
static JUMP_COUNT: AtomicU32 = AtomicU32::new(0);

/// How many bodies are kept per takeoff.
const TAKEOFF_BODIES: usize = 8;
/// The bodies handed a takeoff's speed on its update: three words each (the object; the takeoff's count and whether
/// the next update is still to come; the speed and that frame's step), then the next one to fill.
static TAKEOFF: SpinCell<{ TAKEOFF_BODIES * 3 + 1 }> = SpinCell::new();

/// f_80b97d10's end (`hos_game_jump_speed`): the velocity it wrote (`vec`: x, y, z). Its vertical part, when (host
/// time) and which takeoff it is are kept for the bodies' velocities in the next 50 ms.
pub fn jump_speed(vec: u64) {
    if vec == 0 || mem::at(vec, 0, layout::VEC_SIZE).is_none() {
        return;
    }
    let Some(y) = mem::read::<u32>(vec, layout::VEC_Y) else { return };
    JUMP_BITS.store(y, Ordering::Relaxed);
    JUMP_COUNT.fetch_add(1, Ordering::Relaxed);
    JUMP_NS.store(host_sys::time::now_ns(), Ordering::Release);
}

/// f_804f5030, before its set-velocity call for a body (`hos_game_takeoff_velocity`): `object` the body's object,
/// `velocity` the guest address of the linear velocity the call reads (x, y, z). A body handed the takeoff's speed in
/// the takeoff's own update (within half that frame of f_80b97d10) is kept; on its next call, the vertical speed
/// [`takeoff_rest_speed`] gives. It returns at once while no takeoff is waiting.
#[allow(clippy::cast_precision_loss, reason = "nanoseconds within 50 ms")]
pub fn takeoff_velocity(object: u64, velocity: u64) {
    static LIFTS: AtomicI64 = AtomicI64::new(0);
    let when = JUMP_NS.load(Ordering::Acquire);
    if when == 0 {
        return;
    }
    let since = host_sys::time::now_ns() - when;
    if since > 50_000_000 {
        // (that takeoff is over: the calls return at once again)
        let _ = JUMP_NS.compare_exchange(when, 0, Ordering::Relaxed, Ordering::Relaxed);
        return;
    }
    if !timed() || mem::at(velocity, 0, layout::VEC_SIZE).is_none() {
        return;
    }
    let step = frame_step_bits().map_or(0.0, float);
    let Some(vy) = mem::read::<u32>(velocity, layout::VEC_Y).map(float) else { return };
    let jump = float(JUMP_BITS.load(Ordering::Relaxed));
    let count = JUMP_COUNT.load(Ordering::Relaxed);
    let since = since as f64;
    let next = TAKEOFF.with(|w| {
        let next_at = TAKEOFF_BODIES * 3;
        let mut seen = None;
        for k in 0..TAKEOFF_BODIES {
            if w[k * 3] == object && w[k * 3 + 1] as u32 == count {
                seen = Some(k);
            }
        }
        match seen {
            None => {
                // (the takeoff's own update: a 60 fps frame is 16.7 ms, this one step times that; a body handed the
                // speed later follows Link's a step behind)
                if takeoff_match(vy, jump, step) && since < f64::from(step) * (1e9 / 120.0) {
                    let k = (w[next_at] % TAKEOFF_BODIES as u64) as usize;
                    w[next_at] = w[next_at].wrapping_add(1);
                    w[k * 3] = object;
                    w[k * 3 + 1] = u64::from(count) | 1 << 32;
                    w[k * 3 + 2] = u64::from(bits(vy)) | u64::from(bits(step)) << 32;
                }
                None
            }
            Some(k) => {
                let waiting = w[k * 3 + 1] >> 32 & 1 != 0;
                let (vy0, step0) = (float(w[k * 3 + 2] as u32), float((w[k * 3 + 2] >> 32) as u32));
                if waiting && since >= f64::from(step0) * (1e9 / 120.0) {
                    // (its next update)
                    w[k * 3 + 1] &= u64::from(u32::MAX);
                    Some((vy0, step0))
                } else {
                    None
                }
            }
        }
    });
    let Some((vy0, step0)) = next else { return };
    let speed = takeoff_rest_speed(vy, vy0, step0, step);
    if speed == vy {
        // (still rising: a side hop)
        return;
    }
    if !mem::write::<f32>(velocity, layout::VEC_Y, speed) {
        return;
    }
    if fps_log() {
        let n = LIFTS.fetch_add(1, Ordering::Relaxed) + 1;
        if n % 20 == 1 {
            host_sys::log::info(&format!(
                "game: a jump's takeoff: a body rises {:.1} cm more on the update after it ({:.3} m/s, the game's {:.3}; \
                 steps {:.3}, {:.3}; {n} lifts)",
                100.0 * f64::from(speed - vy) * f64::from(step) / 60.0,
                f64::from(speed),
                f64::from(vy),
                f64::from(step0),
                f64::from(step)
            ));
        }
    }
}

// ---- Link's driven body ----

/// Link's rigid body ([`note_link`], from his update).
static LINK_BODY: AtomicU64 = AtomicU64::new(0);
/// Link's updates, counted there: a carry needs the update before.
static LINK_UPDATES: AtomicU32 = AtomicU32::new(0);
/// The driven body's [`DriveCarry`].
static DRIVE: SpinCell<5> = SpinCell::new();

/// Link's update (`hos_game_note_link`, from host/hos_main.c's `hos_game_lift_player`): his components (actor +624);
/// their +0x50, +0x20, +0x10, +8 is his physics character, whose +0x20 is his rigid body. Each pointer is checked to be
/// in guest memory. The count of his updates goes first, whatever the walk finds.
pub fn note_link(components: u64) {
    LINK_UPDATES.fetch_add(1, Ordering::Relaxed);
    let mut p = components;
    for off in layout::LINK_BODY_WALK {
        p = if p >= layout::HEAP_BASE { mem::read::<u64>(p, off).unwrap_or(0) } else { 0 };
    }
    let (from, len) = layout::BODY_POS_SPAN;
    if p >= layout::HEAP_BASE && mem::at(p, from, len).is_some() {
        LINK_BODY.store(p, Ordering::Relaxed);
    }
}

fn read_vec3(base: u64, offs: [u64; 3]) -> Option<[f32; 3]> {
    Some([mem::read::<f32>(base, offs[0])?, mem::read::<f32>(base, offs[1])?, mem::read::<f32>(base, offs[2])?])
}

/// f_804f5030, on its path for a body driven to a target, before it reads the target (`hos_game_drive_target`):
/// `controller` (its target at +0x3c, its flags at +0x100), `body` (its position at +0x8c, +0x9c, +0xac).
pub fn drive_target(controller: u64, body: u64) {
    static CALLS: AtomicI64 = AtomicI64::new(0);
    if body == 0 || body != LINK_BODY.load(Ordering::Relaxed) {
        return;
    }
    let step = frame_step_bits().map_or(0.0, float);
    let driven = timed()
        && step > 0.0
        && step < 1.0
        && layout::DRIVE_FLAGS
            .read(controller)
            .is_some_and(|f| f & layout::DRIVE_FLAGS_DRIVEN == layout::DRIVE_FLAGS_DRIVEN);
    let t = layout::DRIVE_TARGET;
    let (Some(at), Some(mut target)) = (read_vec3(body, layout::BODY_POS), read_vec3(controller, [t, t + 4, t + 8]))
    else {
        return;
    };
    let game = target;
    let update = LINK_UPDATES.load(Ordering::Relaxed);
    DRIVE.with(|w| {
        let mut st = DriveCarry::from_words(w);
        drive_carry(&mut st, body, update, driven, at, &mut target);
        *w = st.to_words();
    });
    if !driven || same_bits(&game, &target) {
        return;
    }
    let mut out = [0u8; 12];
    for (o, v) in out.as_chunks_mut::<4>().0.iter_mut().zip(target) {
        o.copy_from_slice(&v.to_le_bytes());
    }
    if !mem::write_bytes(controller, t, &out) {
        return;
    }
    if fps_log() && (CALLS.fetch_add(1, Ordering::Relaxed) + 1) % 600 == 0 {
        let d: f32 = (0..3).map(|i| (target[i] - game[i]) * (target[i] - game[i])).sum::<f32>().sqrt();
        host_sys::log::info(&format!(
            "game: Link's driven body: its target carried {:.4} m more than the game's (step {:.3})",
            f64::from(d),
            f64::from(step)
        ));
    }
}

// ---- the cloth ----

/// The time f_81b3aa48 loads from the cloth's step context, times the game's frame step below 60 fps, and above a cap
/// of 60 too unless `HOS_FPS_CLOTH_60=1` (`hos_game_cloth_seconds`).
#[must_use]
pub fn cloth_seconds(seconds_bits: u32, step_bits: u32) -> u32 {
    static CALLS: AtomicI64 = AtomicI64::new(0);
    // (HOS_FPS_CLOTH, the C's A/B of the below-60 fix, is gone: always on)
    let fine = !cloth_60() && timed();
    let seconds = cloth_seconds_rule(seconds_bits, step_bits, fine);
    if fps_log() {
        let n = CALLS.fetch_add(1, Ordering::Relaxed) + 1;
        if n % 600 == 1 {
            host_sys::log::info(&format!(
                "game: cloth time {:.2} ms (the game's {:.2} ms: frame step {:.3}; {n} setups)",
                f64::from(float(seconds) * 1000.0),
                f64::from(float(seconds_bits) * 1000.0),
                f64::from(float(step_bits)),
            ));
        }
    }
    seconds
}

/// The cloth's [`ClothGate`], and `HOS_FPS_LOG`'s counts (the jobs and their solves).
static CLOTH: SpinCell<4> = SpinCell::new();

/// f_81b47080's head, the cloth's solve job (`hos_game_cloth_solve`): `step_bits` the game's frame step. `false`: the
/// job returns at once, the cloth held this frame. Only `HOS_FPS_CLOTH_60=1` holds frames: at most 60 solves a
/// second above a cap of 60, each a 60th, so the cloth keeps the console's speed (#2987) but steps between solves. By
/// default (delta time) every frame solves and [`cloth_seconds`] makes each solve the frame's own time instead.
#[must_use]
pub fn cloth_solve(step_bits: u32) -> bool {
    let on = cloth_60();
    let t = timed();
    if !on || !t {
        // (off, or a cap of 60: every job solves, and nothing shared is touched)
        return true;
    }
    // (no clock: the gate stands aside)
    let probe = step_object();
    let clock = if probe != 0 { layout::STEP_CLOCK.read(probe).unwrap_or(f64::NAN) } else { f64::NAN };
    let step = float(step_bits);
    let log = fps_log();
    let (solve, said) = CLOTH.with(|w| {
        let mut g = ClothGate::from_words(&[w[0], w[1]]);
        let solve = cloth_gate_step(&mut g, clock, step, on, t);
        [w[0], w[1]] = g.to_words();
        let mut said = None;
        if log {
            w[3] += u64::from(solve);
            w[2] += 1;
            if w[2] % 600 == 0 {
                said = Some((w[3], w[2]));
                w[3] = 0;
            }
        }
        (solve, said)
    });
    if let Some((solved, calls)) = said {
        host_sys::log::info(&format!(
            "game: cloth solved {solved} of the last 600 solve jobs (step {:.3}, HOS_FPS_CLOTH_60; {calls} jobs)",
            f64::from(step)
        ));
    }
    solve
}

// ---- the sites' callbacks ----

fn low32(g: &GuestCtx<'_>, v: usize) -> u32 {
    g.vreg(v)[0] as u32
}

/// Sets the low 64 bits of vector register `v` to a 32-bit value, the high half kept (the C's `vreg[v][0] = x`).
fn set_low32(g: &mut GuestCtx<'_>, v: usize, x: u32) {
    let [_, hi] = g.vreg(v);
    g.set_vreg(v, [u64::from(x), hi]);
}

/// cloth.solve (entry, can return): the game's frame step to the gate; a frame it holds returns at once with the job's
/// own result, 0.
fn cloth_solve_site(g: &mut GuestCtx<'_>) -> i32 {
    if cloth_solve(cloth_clock_bits()) {
        return 0;
    }
    g.set_x(layout::RESULT_REG, 0);
    1
}

pub(crate) fn on_cloth_solve(cx: &mut SiteCx<'_, '_>) -> i32 {
    cloth_solve_site(cx.guest())
}

/// horse.jumpStep (branch, before the `b.pl` past the slow-motion branch): taken when the step is the whole frame's.
pub(crate) fn on_horse_jump_step(cx: &mut SiteCx<'_, '_>) -> i32 {
    i32::from(horse_whole_step(low32(cx.guest(), layout::HORSE_STEP_VREG)))
}

/// physics.solverSteps and physics.solverStepsOther (after `fcvtzs w1, s0`): w1 the host's count, the game's at a cap
/// of 60.
pub(crate) fn on_physics_solver_steps(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let n = solver_steps(
        g.w(layout::SOLVER_COUNT_REG),
        low32(g, layout::SOLVER_SCALED_VREG),
        low32(g, layout::SOLVER_PER_FRAME_VREG),
    );
    g.set_w(layout::SOLVER_COUNT_REG, n);
    0
}

/// sound.job (entry, can return): the gate holds the job (non-zero) or runs it.
pub(crate) fn on_sound_job(cx: &mut SiteCx<'_, '_>) -> i32 {
    i32::from(!sound_gate(cx.guest().w(layout::SOUND_PHASE_REG)))
}

/// sound.jobStep (after `ldr s0, [x8, #0x10]`): the step the engine gets, a whole one while the gate holds the job to
/// whole steps, 0 on a frame it held.
pub(crate) fn on_sound_job_step(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let s = sound_job_step(low32(g, layout::SOUND_STEP_VREG));
    set_low32(g, layout::SOUND_STEP_VREG, s);
    0
}

/// sound.moduleUpdate and sound.moduleUpdateLate (jump, before phase 0's call of a module, x0 the module): non-zero
/// skips the call of the music manager or the song playbacks' note module on a frame the gate held.
pub(crate) fn on_sound_module(cx: &mut SiteCx<'_, '_>) -> i32 {
    let module = cx.guest().x(layout::SOUND_MODULE_REG);
    i32::from(sound_module_held(layout::MODULE_VTABLE.read(module).unwrap_or(0)))
}

/// sound.systemUpdate (jump, after phase 0's call of the sound system's update): non-zero skips the rest of f_80435860
/// on a frame the gate held.
pub(crate) fn on_sound_system(_cx: &mut SiteCx<'_, '_>) -> i32 {
    i32::from(sound_system_held())
}

/// sound.systemHeld (jump, in the sound system's update after it took the queued commands): non-zero skips its flush,
/// the engine's calls and preserves its count on a frame the gate held, for the sound system's update alone.
pub(crate) fn on_sound_system_held(cx: &mut SiteCx<'_, '_>) -> i32 {
    if !SOUND_HELD.load(Ordering::Relaxed) {
        return 0;
    }
    let g = cx.guest();
    let engine = g.x(layout::SOUND_ENGINE_REG);
    if engine == 0 || mem::read::<u64>(layout::sound_engine_slot(), 0) != Some(engine) {
        return 0;
    }
    let Some(count) = layout::SOUND_COUNT.read(g.x(layout::SOUND_SYSTEM_REG)) else { return 0 };
    // The jump skips the load, so supply the value that the epilogue's add brings back to the original count.
    g.set_w(layout::SOUND_COUNT_REG, count.wrapping_sub(1));
    1
}

/// music.update (entry): the change flags held back since its last run are this run's.
pub(crate) fn on_music_update(_cx: &mut SiteCx<'_, '_>) -> i32 {
    bgm_begin();
    0
}

/// music.time (after `ldr s9, [x8, #0x18]`): its step and its seconds, the seconds with the step as the game wrote it.
fn music_time_site(g: &mut GuestCtx<'_>) {
    let step = sound_step(low32(g, layout::MUSIC_STEP_VREG));
    set_low32(g, layout::MUSIC_STEP_VREG, step);
    let game_step = layout::MUSIC_TIME_STEP.read(g.x(layout::MUSIC_TIME_REG)).unwrap_or(0);
    let seconds = sound_seconds(low32(g, layout::MUSIC_SECONDS_VREG), game_step);
    set_low32(g, layout::MUSIC_SECONDS_VREG, seconds);
}

pub(crate) fn on_music_time(cx: &mut SiteCx<'_, '_>) -> i32 {
    music_time_site(cx.guest());
    0
}

/// music.changeFlags and the three after it (after `ldrb w8, [x26, #0x898]`): the byte with the flags the gate held
/// back.
pub(crate) fn on_music_change_flags(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let at = g.x(layout::MUSIC_MANAGER_REG).wrapping_add(layout::BGM_FLAGS);
    let v = bgm_flags(at, g.x(layout::MUSIC_FLAGS_REG));
    g.set_x(layout::MUSIC_FLAGS_REG, v);
    0
}

/// physics.driveTarget (after `ldr x23, [x20, #0xf0]`): the controller and its body, before the target is read.
pub(crate) fn on_physics_drive_target(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    drive_target(g.x(layout::DRIVE_CONTROLLER_REG), g.x(layout::DRIVE_BODY_REG));
    0
}

/// physics.driveTargetOther (after `ldr x24, [x20, #0xf0]`): the same on the path's other copy.
pub(crate) fn on_physics_drive_target_other(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    drive_target(g.x(layout::DRIVE_CONTROLLER_REG), g.x(layout::DRIVE_BODY_OTHER_REG));
    0
}

/// cloth.time (after `ldr d0, [x22, #8]`): its low half the host's time, by the game's frame step; the high half as
/// loaded.
fn cloth_time_site(g: &mut GuestCtx<'_>) {
    let [v, hi] = g.vreg(layout::CLOTH_TIME_VREG);
    let low = cloth_seconds(v as u32, cloth_clock_bits());
    g.set_vreg(layout::CLOTH_TIME_VREG, [(v & 0xffff_ffff_0000_0000) | u64::from(low), hi]);
}

pub(crate) fn on_cloth_time(cx: &mut SiteCx<'_, '_>) -> i32 {
    cloth_time_site(cx.guest());
    0
}

/// physics.floorCarry and the two after it (allow, the `b.gt` to the tenth): asked only when the game's own test
/// holds.
pub(crate) fn on_physics_floor_carry(cx: &mut SiteCx<'_, '_>) -> i32 {
    i32::from(floor_carry_slow(low32(cx.guest(), layout::FLOOR_INV_DT_VREG)))
}

/// song.noteCue (before the instruction after f_832b2af0's call of f_832b7b50): the flag through the rule, as site 0.
pub(crate) fn on_song_note_cue(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let v = song_cue(0, g.x(layout::SONG_CUE_REG));
    g.set_x(layout::SONG_CUE_REG, v);
    0
}

/// song.noteCueOther (the same after f_832b2dc0's call): site 1.
pub(crate) fn on_song_note_cue_other(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let v = song_cue(1, g.x(layout::SONG_CUE_REG));
    g.set_x(layout::SONG_CUE_REG, v);
    0
}

/// steer.rate* (replace `fmul s<d>, s0, s<m>`): s<d> = s0 / s<m> while 0 < s8 (the step) < 1, its bits tested as the
/// patch did (no host float compare, no guest flag changed); else the game's multiply, s0 * s<m> (its zero's sign from
/// the operands'), both through the runtime's exact helpers the lift's own fall back to, so the value and FPSR are the
/// Arm ones.
fn steer_rate(g: &mut GuestCtx<'_>, (d, m): (usize, usize)) {
    let a = low32(g, layout::STEER_RATE_VREG);
    let b = low32(g, m);
    let z = (a ^ b) & 0x8000_0000;
    let v = if steer_divides(low32(g, layout::STEER_STEP_VREG)) { g.fpe_div32(a, b) } else { g.fpe_fma32(a, b, z) };
    g.set_vreg(d, [u64::from(v), 0]);
}

/// steer.rateLower (replace `fmul s1, s0, s1`).
pub(crate) fn on_steer_rate_lower(cx: &mut SiteCx<'_, '_>) -> i32 {
    steer_rate(cx.guest(), layout::STEER_LOWER);
    0
}

/// steer.rateUpper (replace `fmul s0, s0, s8`).
pub(crate) fn on_steer_rate_upper(cx: &mut SiteCx<'_, '_>) -> i32 {
    steer_rate(cx.guest(), layout::STEER_UPPER);
    0
}

/// jump.takeoffSpeed (after f_80b97d10's last store of the takeoff speed to the vector at x19): the speed kept.
pub(crate) fn on_jump_takeoff_speed(cx: &mut SiteCx<'_, '_>) -> i32 {
    jump_speed(cx.guest().x(layout::JUMP_VEC_REG));
    0
}

/// jump.takeoffVelocity (before f_804f5030's set-velocity call: x19 the body's object, x2 its linear velocity).
pub(crate) fn on_jump_takeoff_velocity(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    takeoff_velocity(g.x(layout::TAKEOFF_OBJECT_REG), g.x(layout::TAKEOFF_VELOCITY_REG));
    0
}

/// navi.turnHeading (after `ldurb w8, [x29, #-0x6c]`): the turned heading, before it is projected onto her up vector's
/// plane.
fn navi_turn_heading_site(g: &mut GuestCtx<'_>) {
    if !timed() {
        return;
    }
    let step = frame_step_bits().map_or(0.0, float);
    let heading = layout::NAVI_HEADING_VREGS.map(|v| float(low32(g, v)));
    let up = layout::NAVI_UP_VREGS.map(|v| float(low32(g, v)));
    if let Some(h) = navi_heading_rule(heading, up, step, true) {
        for (v, x) in layout::NAVI_HEADING_VREGS.into_iter().zip(h) {
            set_low32(g, v, bits(x));
        }
    }
}

pub(crate) fn on_navi_turn_heading(cx: &mut SiteCx<'_, '_>) -> i32 {
    navi_turn_heading_site(cx.guest());
    0
}

/// camera.followSpeed (after `fsqrt s0, s0`): the distance Link moved since the camera's last update, before it is
/// divided by the camera's parameter, a 60 fps frame's move. The frame's step, as Navi's turn takes it; the camera's own
/// (s10, its update's [x1+8]) was the same value at every update read in the game, at 60 and at 120 fps.
fn camera_follow_speed_site(g: &mut GuestCtx<'_>) {
    if !timed() {
        return;
    }
    let step = frame_step_bits().map_or(0.0, float);
    let dist = low32(g, layout::FOLLOW_DIST_VREG);
    let v = follow_distance_rule(dist, step, true);
    if v != dist {
        set_low32(g, layout::FOLLOW_DIST_VREG, v);
    }
}

pub(crate) fn on_camera_follow_speed(cx: &mut SiteCx<'_, '_>) -> i32 {
    camera_follow_speed_site(cx.guest());
    0
}

/// This module's engine callbacks, by site (for `engine::install`).
pub(crate) const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[
    ("cloth.solve", on_cloth_solve),
    ("horse.jumpStep", on_horse_jump_step),
    ("physics.solverSteps", on_physics_solver_steps),
    ("physics.solverStepsOther", on_physics_solver_steps),
    ("sound.job", on_sound_job),
    ("sound.jobStep", on_sound_job_step),
    ("sound.moduleUpdate", on_sound_module),
    ("sound.moduleUpdateLate", on_sound_module),
    ("sound.systemUpdate", on_sound_system),
    ("sound.systemHeld", on_sound_system_held),
    ("music.update", on_music_update),
    ("music.time", on_music_time),
    ("music.changeFlags", on_music_change_flags),
    ("music.changeFlags1", on_music_change_flags),
    ("music.changeFlags2", on_music_change_flags),
    ("music.changeFlags6", on_music_change_flags),
    ("physics.driveTarget", on_physics_drive_target),
    ("physics.driveTargetOther", on_physics_drive_target_other),
    ("cloth.time", on_cloth_time),
    ("physics.floorCarry", on_physics_floor_carry),
    ("physics.floorCarryOther", on_physics_floor_carry),
    ("physics.floorCarryThird", on_physics_floor_carry),
    ("song.noteCue", on_song_note_cue),
    ("song.noteCueOther", on_song_note_cue_other),
    ("steer.rateLower", on_steer_rate_lower),
    ("steer.rateUpper", on_steer_rate_upper),
    ("jump.takeoffSpeed", on_jump_takeoff_speed),
    ("jump.takeoffVelocity", on_jump_takeoff_velocity),
    ("navi.turnHeading", on_navi_turn_heading),
    ("camera.followSpeed", on_camera_follow_speed),
];

#[cfg(test)]
mod tests {
    use super::*;

    /// The tests that drive the live gate or set `frame.seconds`: those are shared by every test thread.
    static LIVE: std::sync::Mutex<()> = std::sync::Mutex::new(());

    fn live() -> std::sync::MutexGuard<'static, ()> {
        let guard = LIVE.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        // (whatever a test before it left: no timed step, no multiplier, the gate clean)
        crate::video::publish_step(0, crate::video::CAP_CONSOLE, 100);
        sound_gate(0);
        guard
    }

    #[test]
    fn the_switch_rule_reads_off_in_any_case_and_trimmed() {
        for v in ["", "  ", "0", "false", "OFF", " no\r\n", "\tFalse "] {
            assert!(value_off(v), "{v:?}");
        }
        for v in ["1", "on", "yes", "00", "offf", "2000"] {
            assert!(!value_off(v), "{v:?}");
        }
        assert_eq!(hex(0), "0");
        assert_eq!(hex(0x8045_6da4), "0x80456da4");
    }

    #[test]
    fn a_spin_cell_keeps_its_words_between_runs() {
        let c: SpinCell<2> = SpinCell::new();
        c.with(|w| *w = [1, 2]);
        assert_eq!(c.with(|w| *w), [1, 2]);
    }

    #[test]
    fn the_movie_clock_never_goes_back_across_a_change_of_clocks() {
        let mut t = MovieTime::default();
        assert_eq!(t.step(false, 1000), 1000);
        assert_eq!(t.step(true, 50), 1000, "the game clock goes on from the wall's last");
        assert_eq!(t.step(true, 80), 1030);
        assert_eq!(t.step(false, 900), 1030, "never back");
        assert_eq!(MovieTime::from_words(t.to_words()), t);
    }

    #[test]
    fn the_sound_gate_runs_once_a_whole_step_at_120_fps() {
        let mut g = SoundGate::default();
        let runs: Vec<bool> = (0..6).map(|_| sound_gate_step(&mut g, 0, 0.5, true)).collect();
        assert_eq!(runs, [false, true, false, true, false, true]);
        assert!(!sound_gate_step(&mut g, 0, 0.5, true));
        assert!(!sound_gate_step(&mut g, 3, 0.0, true), "the other phases follow phase 0");
        assert!(sound_gate_step(&mut g, 0, 1.02, true), "a whole step runs and keeps the remainder");
        assert_eq!(g.part, 0.5);
        assert!(sound_gate_step(&mut g, 0, f32::NAN, true));
        assert_eq!(g, SoundGate::default(), "NaN clears the remainder");
        assert!(sound_gate_step(&mut g, 0, 0.5, false), "a cap of 60: every phase");
        assert_eq!(SoundGate::from_word(0), SoundGate::default());
        let held = SoundGate { part: 0.25, run: false };
        assert_eq!(SoundGate::from_word(held.to_word()), held);
    }

    /// A test build's sound classes: the two modules the gate holds back with the rest, the one it never holds back,
    /// and a further module (a game build names its own in the tables).
    const MUSIC_CLASS: u64 = 0x8f00_0000;
    const SONG_NOTE_CLASS: u64 = 0x8f00_0100;
    const CUE_CLASS: u64 = 0x8f00_0200;
    const OTHER_CLASS: u64 = 0x8f00_0300;

    /// The sound classes of the build under test.
    fn fake_classes() {
        crate::locations::fake::reset();
        crate::locations::fake::set(Location::sound_musicVtable, MUSIC_CLASS);
        crate::locations::fake::set(Location::sound_songNoteVtable, SONG_NOTE_CLASS);
        crate::locations::fake::set(Location::sound_eventCueVtable, CUE_CLASS);
    }

    #[test]
    fn a_held_frame_runs_phase_0_with_no_step_and_skips_the_counting_modules() {
        // (a sound event queued for one frame is taken by phase 0's run of that frame: at 144 fps the Lens of Truth's
        // on and off sounds were lost on the held ones, Longshot #2721)
        fake_classes();
        for fps in [120.0f32, 144.0, 165.0, 240.0] {
            let step = 60.0 / fps;
            let (mut g, mut runs, mut clock) = (SoundGate::default(), 0u32, 0.0f32);
            for _ in 0..2400 {
                let run = sound_gate_step(&mut g, 0, step, true);
                let held = !g.run;
                assert!(sound_phase_runs(run, 0), "phase 0 on every frame");
                assert_eq!(sound_phase_runs(sound_gate_step(&mut g, 1, 1.0, true), 1), run);
                assert_eq!(sound_phase_runs(sound_gate_step(&mut g, 2, 1.0, true), 2), run);
                clock += float(sound_job_step_rule(bits(step), held, true));
                assert_eq!(sound_module_held_rule(MUSIC_CLASS, held), !run, "the modules that count the job's runs");
                assert_eq!(sound_module_held_rule(SONG_NOTE_CLASS, held), !run);
                assert!(!sound_module_held_rule(CUE_CLASS, held), "the cues' module on every frame");
                runs += u32::from(run);
            }
            assert_eq!(clock, runs as f32, "the engine handed a whole step a run and none between");
            let real = 2400.0 * step;
            assert!((clock - real).abs() <= 0.01 * real, "its clock is the real one: {clock} of {real}");
        }
        let mut g = SoundGate::default();
        assert!(!sound_gate_step(&mut g, 0, 0.5, true));
        assert!(sound_gate_step(&mut g, 0, 0.5, false) && g.run, "a cap of 60 holds no frame");
    }

    /// With the cues' class unnamed, no module is held back: the rule cannot single the cues out, so it singles none out.
    #[test]
    fn a_build_naming_no_cue_class_holds_no_module_back() {
        crate::locations::fake::reset();
        crate::locations::fake::set(Location::sound_eventCueVtable, 0);
        assert_eq!(layout::event_cue_vtable(), 0, "this build names no cue class");
        assert!(!sound_module_held_rule(MUSIC_CLASS, true), "a held frame holds nothing back");
        assert!(!sound_module_held_rule(CUE_CLASS, true));
        assert!(!sound_module_held_rule(0, true), "not even an unread module");
        crate::locations::fake::set(Location::sound_eventCueVtable, CUE_CLASS);
        assert!(sound_module_held_rule(MUSIC_CLASS, true), "named, and the rule is the rule");
        assert!(!sound_module_held_rule(CUE_CLASS, true), "except the cues own class");
    }

    #[test]
    fn a_held_frame_leaves_the_sound_engine_and_its_modules_to_the_next_run() {
        // (the sound system's update counts its own calls and hands work to the audio thread. Updated on every frame,
        // about 220 times a second at a cap of 240, its finished voices stayed started for good within a minute or two:
        // no new sound effect or voice played, and the music went next)
        fake_classes();
        let other = OTHER_CLASS;
        for fps in [120.0f32, 144.0, 165.0, 200.0, 240.0, 360.0, 480.0] {
            let step = 60.0 / fps;
            let frames = (fps * 10.0) as u32;
            let (mut g, mut runs, mut tails, mut cues, mut others) = (SoundGate::default(), 0u32, 0u32, 0u32, 0u32);
            for _ in 0..frames {
                let run = sound_gate_step(&mut g, 0, step, true);
                let held = !g.run;
                runs += u32::from(run);
                if sound_phase_runs(run, 0) {
                    tails += u32::from(!sound_system_held_rule(held));
                    cues += u32::from(!sound_module_held_rule(CUE_CLASS, held));
                    others += u32::from(!sound_module_held_rule(other, held));
                }
            }
            assert_eq!(tails, runs, "{fps} fps: the phase-0 tail ran {tails} times for {runs} whole steps");
            assert_eq!(others, runs, "{fps} fps: another module ran {others} times for {runs} whole steps");
            assert_eq!(cues, frames, "{fps} fps: the cues' module on every frame (a cue queued for one frame)");
        }
        // (a cap of 60: no frame held, everything on every frame)
        let mut g = SoundGate::default();
        for _ in 0..600 {
            let run = sound_gate_step(&mut g, 0, 0.5, false);
            assert!(run && sound_phase_runs(run, 0) && g.run);
            assert!(!sound_system_held_rule(!g.run) && !sound_module_held_rule(other, !g.run));
        }
    }

    #[test]
    fn the_sound_sites_hold_only_the_sound_systems_timed_part_and_phase_0_tail() {
        let _live = live();
        use crate::engine::run_site;
        use host_sys::fake;

        let (sound, effects) = (0x8800_0000, 0x8800_1000);
        let (sound_engine, effects_engine) = (0x8800_2000, 0x8800_3000);
        let engine_slot = 0x8300_0000;
        fake::reset();
        fake_classes();
        crate::locations::fake::set(Location::sound_engineSlot, engine_slot);
        fake::map(sound, 0x1000);
        fake::map(effects, 0x1000);
        fake::map(engine_slot, 8);
        fake::write_u64(engine_slot, sound_engine);

        let update = |system, engine, count: u32, jump: bool| {
            fake::write(system + 0x998, &count.to_le_bytes());
            let mut regs = guest::Ctx::zeroed();
            regs.x[19] = system;
            regs.x[21] = engine;
            regs.x[8] = 0x1234_5678_9abc_def0;
            let answer = run_site("sound.systemHeld", &mut regs);
            assert_eq!(answer, i32::from(jump), "system {system:#x}, count {count}");
            // The full path loads the count into w8. Both paths then add one and store it.
            let before_add = if answer != 0 {
                assert_eq!(regs.x[8] >> 32, 0, "the callback writes w8");
                regs.x[8] as u32
            } else {
                assert_eq!(regs.x[8], 0x1234_5678_9abc_def0, "the full path keeps its registers");
                mem::read::<u32>(system, 0x998).unwrap()
            };
            assert_eq!(before_add.wrapping_add(1), count.wrapping_add(u32::from(!jump)));
        };

        // Only this test drives the live gate. A half step holds the frame, the next one runs.
        assert!(sound_gate_at(0, 0.5, false, 1.0), "a cap of 60");
        update(sound, sound_engine, 41, false);
        assert!(sound_gate_at(0, 0.5, true, 1.0), "phase 0 on a held frame");
        assert!(!sound_gate_at(1, 1.0, true, 1.0) && !sound_gate_at(2, 1.0, true, 1.0));
        assert!(sound_module_held(MUSIC_CLASS) && sound_module_held(SONG_NOTE_CLASS));
        assert!(sound_module_held(OTHER_CLASS), "another module");
        assert!(!sound_module_held(CUE_CLASS), "the cues' module");
        assert_eq!(sound_job_step(bits(0.5)), 0);
        let mut regs = guest::Ctx::zeroed();
        assert_eq!(run_site("sound.systemUpdate", &mut regs), 1, "the phase-0 tail is held");
        update(sound, sound_engine, 41, true);
        update(sound, sound_engine, 0, true);
        update(effects, effects_engine, 7, false);
        fake::write_u64(engine_slot, 0);
        update(sound, 0, 41, false);
        fake::write_u64(engine_slot, sound_engine);
        regs.x[19] = 0;
        regs.x[21] = sound_engine;
        assert_eq!(run_site("sound.systemHeld", &mut regs), 0, "the count could not be read");

        assert!(sound_gate_at(0, 0.5, true, 1.0) && sound_gate_at(1, 1.0, true, 1.0));
        assert!(!sound_module_held(MUSIC_CLASS), "a frame the job runs");
        assert!(!sound_module_held(OTHER_CLASS));
        assert_eq!(run_site("sound.systemUpdate", &mut regs), 0, "the phase-0 tail runs");
        update(sound, sound_engine, u32::MAX, false);
        update(effects, effects_engine, 7, false);
    }

    #[test]
    fn the_sound_feed_is_a_whole_step_while_held() {
        let half = bits(0.5);
        assert_eq!(sound_step_rule(half, true), bits(1.0));
        assert_eq!(sound_step_rule(half, false), half);
        assert_eq!(sound_step_rule(bits(1.5), true), bits(1.5));
        assert_eq!(sound_seconds_rule(bits(1.0 / 120.0), half, true), bits((1.0f32 / 120.0) / 0.5));
        assert_eq!(sound_seconds_rule(bits(0.25), bits(2.0), true), bits(0.25));
    }

    #[test]
    fn fast_forward_keeps_the_sound_job_at_60_hz() {
        // (a held 4x at a cap of 240: each frame's game step is about 1, a 60th of real time is 4 of them. Counted in
        // game steps the job ran on every frame and left voices started for good; it runs every 4th frame, handed 4)
        let (whole, step) = (4.0f32, 1.0f32);
        let (mut g, mut f) = (SoundGate::default(), SoundFeed::default());
        let mut runs = 0;
        let mut handed = 0.0f32;
        for _ in 0..240 {
            let run = sound_gate_step_ff(&mut g, &mut f, 0, step, true, whole);
            runs += u32::from(run);
            handed += float(sound_job_step_rule_ff(bits(step), !run, true, f.handed));
        }
        assert_eq!(runs, 60, "60 runs in a second of real time, as at a cap of 60");
        assert!((handed - 240.0).abs() < 1e-3, "every game step handed to the engine: {handed}");
        assert_eq!(sound_step_rule_ff(bits(1.0), true, whole), bits(4.0));
        assert_eq!(sound_seconds_rule_ff(bits(1.0 / 60.0), bits(1.0), true, whole), bits(4.0 / 60.0));
        // (not held: the same as the plain rules, bit for bit)
        let (mut a, mut b, mut fa) = (SoundGate::default(), SoundGate::default(), SoundFeed::default());
        for i in 0..100 {
            let s = 0.25 + (i % 7) as f32 * 0.1;
            assert_eq!(sound_gate_step_ff(&mut a, &mut fa, 0, s, true, 1.0), sound_gate_step(&mut b, 0, s, true));
            assert_eq!((a.part.to_bits(), fa.handed), (b.part.to_bits(), 1.0));
        }
    }

    #[test]
    fn letting_go_of_fast_forward_keeps_the_60_hz_cadence() {
        // (bot review F1: three frames at 4x and a cap of 240 leave three quarters of a 60th; let go, the steps are
        // 0.25. Counted in game steps the remainder of 3 ran the job on four frames running. In 60ths of real time it
        // runs once, handed the 3.25 game steps since the last run, then every 4th frame, handed 1)
        let (mut g, mut f) = (SoundGate::default(), SoundFeed::default());
        let mut runs = Vec::new();
        let mut handed = 0.0f32;
        for i in 0..40 {
            let (step, whole) = if i < 7 { (1.0, 4.0) } else { (0.25, 1.0) };
            let run = sound_gate_step_ff(&mut g, &mut f, 0, step, true, whole);
            if run {
                runs.push(i);
                handed += f.handed;
            }
        }
        assert_eq!(runs, [3, 7, 11, 15, 19, 23, 27, 31, 35, 39], "one run each 60th of real time across the change");
        let given = 4.0 + 3.25 + 8.0 * 1.0;
        assert!((handed - given).abs() < 1e-4, "the game time handed: {handed}, not {given}");
        // (and taken up again: half a 60th at 1x, then 4x: the run hands the half step and the rest at 4x)
        let (mut g, mut f) = (SoundGate::default(), SoundFeed::default());
        assert!(!sound_gate_step_ff(&mut g, &mut f, 0, 0.5, true, 1.0));
        assert!(!sound_gate_step_ff(&mut g, &mut f, 0, 1.0, true, 4.0));
        assert!(sound_gate_step_ff(&mut g, &mut f, 0, 1.0, true, 4.0));
        assert!((f.handed - 2.5).abs() < 1e-6, "0.5 at 1x and 2 at 4x: {}", f.handed);
        // (bot review F7: three short 4x frames, then a full 1x frame: it runs with its own step and all 3 pending (the
        //  2.25 owed and the remainder's 0.75), 4 in all; the next run is a whole 60th of real time later)
        let (mut g, mut f) = (SoundGate::default(), SoundFeed::default());
        for _ in 0..3 {
            assert!(!sound_gate_step_ff(&mut g, &mut f, 0, 1.0, true, 4.0));
        }
        assert!(sound_gate_step_ff(&mut g, &mut f, 0, 1.0, true, 1.0));
        assert!((f.handed - 4.0).abs() < 1e-6, "a full frame after letting go: {}", f.handed);
        assert_eq!(sound_step_rule_ff(bits(1.0), true, f.handed), bits(4.0), "the music manager");
        assert_eq!(sound_job_step_rule_ff(bits(1.0), false, true, f.handed), bits(4.0), "the engine");
        assert!((float(sound_seconds_rule_ff(bits(1.0 / 60.0), bits(1.0), true, f.handed)) - 4.0 / 60.0).abs() < 1e-7);
        // (nothing left pending: full frames after it hand their own step, and partial ones run a 60th later)
        assert!(sound_gate_step_ff(&mut g, &mut f, 0, 1.0, true, 1.0));
        assert_eq!(f.handed, 1.0);
        let runs: Vec<bool> = (0..4).map(|_| sound_gate_step_ff(&mut g, &mut f, 0, 0.25, true, 1.0)).collect();
        assert_eq!(runs, [false, false, false, true]);
        assert_eq!(f.handed, 1.0);
        // (the game time handed is the game time played: 3 at 4x, 2 full, 4 quarters)
        // (with no change of multiplier a full frame keeps the remainder, as main: 0.5, then a full 1.0 hands 1.0)
        let (mut g, mut f) = (SoundGate::default(), SoundFeed::default());
        assert!(!sound_gate_step_ff(&mut g, &mut f, 0, 0.5, true, 1.0));
        assert!(sound_gate_step_ff(&mut g, &mut f, 0, 1.0, true, 1.0));
        assert_eq!((f.handed, g.part), (1.0, 0.5));
        // (and with nothing owed a full frame hands its own step, as before, bit for bit)
        assert_eq!(sound_seconds_rule_ff(bits(0.3), bits(1.5), true, 1.5), bits(0.3));
    }

    #[test]
    fn the_gate_takes_the_published_step_the_games_step_was_made_from() {
        let (four, one) = ((bits(1.0 / 60.0), 4.0f32), (bits(0.25 / 60.0), 1.0f32));
        assert_eq!(step_pair_for(1.0, [one, four]), four, "the newest is the next frame's: the one before it");
        assert_eq!(step_pair_for(0.25, [one, four]), one, "the newest is the step's own");
        assert_eq!(step_pair_for(0.6, [one, four]), one, "neither: the newest");
        assert_eq!(step_pair_for(1.0, [one, (0, 1.0)]), one, "nothing before: the newest");
        assert_eq!(step_pair_for(1.0, [four, four]), four);

        // (F3's tie: two steps in a row of the same seconds at different multipliers. The newer one is published a
        // little longer, past the match's tolerance, so the game's step names its own pair whichever it was made from)
        // (the timing state is shared with the live-hook tests: hold their guard through the final reset, #3716 F8)
        let _live = live();
        crate::video::publish_step(bits(1.0 / 60.0), 240, 400);
        crate::video::publish_step(bits(1.0 / 60.0), 240, 100);
        let pairs = crate::video::timed_steps();
        assert_ne!(pairs[0].0, bits(1.0 / 60.0), "the newer step is not the older one's seconds");
        assert_eq!(step_pair_for(1.0, pairs), pairs[1], "a step made from the 4x frame finds the 4x pair");
        assert_eq!(
            step_pair_for(float(pairs[0].0) * 60.0, pairs),
            pairs[0],
            "one made from the 1x frame finds its own"
        );
        crate::video::publish_step(bits(0.25 / 60.0), 240, 400);
        crate::video::publish_step(bits(0.25 / 60.0), 240, 100);
        let pairs = crate::video::timed_steps();
        assert_eq!(step_pair_for(0.25, pairs), pairs[1], "the same below one step");
        assert_eq!(step_pair_for(float(pairs[0].0) * 60.0, pairs), pairs[0]);
        // (the same multiplier: no tie to break, the seconds as they are)
        crate::video::publish_step(bits(1.0 / 60.0), 240, 100);
        assert_eq!(crate::video::timed_steps()[0].0, bits(1.0 / 60.0));
        crate::video::publish_step(0, 60, 100);
    }

    #[test]
    fn fast_forward_through_the_live_sound_hooks() {
        // (bot review F4: the registered callbacks, a timed frame and Fast-forward published with the step as the
        // presents publish it (video::publish_step): the cadence and the steps the engine and the music manager get)
        let _live = live();
        use crate::engine::run_site;
        use crate::locations;
        use host_sys::fake;

        let (slot, object, time, music) = (0x8900_0000, 0x8900_1000, 0x8900_2000, 0x8900_3000);
        locations::fake::set(Location::time_slot, slot);
        fake::map(slot, 8);
        fake::map(object, 8);
        fake::map(time, 0x20);
        fake::map(music, 0x20);
        fake::write_u64(slot, object);
        fake::write_u64(object, time);
        // (one frame: its step, the seconds and the multiplier published with it, the job's phase 0, the engine's step,
        //  and on a run the music manager's step and seconds; `cap` the host's)
        let frame = |step: f32, cap: u32, pct: i32, publish: bool| -> (bool, f32, Option<(f32, f32)>) {
            fake::write(time + 0x10, &bits(step).to_le_bytes());
            fake::write(music + 16, &bits(step).to_le_bytes());
            if publish {
                crate::video::publish_step(bits(step / 60.0), cap, pct);
            }
            // (the job's three calls a frame: phase 0 runs on every frame, phases 1 and 2 on the gate's runs)
            let phase = |p: u64| {
                let mut regs = guest::Ctx::zeroed();
                regs.x[layout::SOUND_PHASE_REG] = p;
                run_site("sound.job", &mut regs) == 0
            };
            assert!(phase(0), "phase 0 runs on every frame");
            let run = phase(1);
            assert_eq!(phase(2), run, "phases 1 and 2 together");
            let mut regs = guest::Ctx::zeroed();
            regs.vreg[layout::SOUND_STEP_VREG] = [u64::from(bits(step)), 0];
            run_site("sound.jobStep", &mut regs);
            let engine = float(regs.vreg[layout::SOUND_STEP_VREG][0] as u32);
            let feed = run.then(|| {
                let mut regs = guest::Ctx::zeroed();
                regs.vreg[layout::MUSIC_STEP_VREG] = [u64::from(bits(step)), 0];
                regs.vreg[layout::MUSIC_SECONDS_VREG] = [u64::from(bits(step / 60.0)), 0];
                regs.x[layout::MUSIC_TIME_REG] = music;
                run_site("music.time", &mut regs);
                (
                    float(regs.vreg[layout::MUSIC_STEP_VREG][0] as u32),
                    float(regs.vreg[layout::MUSIC_SECONDS_VREG][0] as u32),
                )
            });
            (run, engine, feed)
        };
        // (a cap of 60 without the step: the gate starts clean)
        crate::video::publish_step(0, 60, 100);
        assert!(sound_gate(0));

        // A held 4x at a cap of 240: every 4th frame runs, the engine and the music manager handed 4 (4/60 s).
        let mut runs = Vec::new();
        for i in 0..16 {
            let (run, engine, feed) = frame(1.0, 240, 400, true);
            if run {
                runs.push(i);
                assert_eq!(engine, 4.0, "the engine's step on a run");
                let (step, seconds) = feed.expect("the music manager runs with the job");
                assert_eq!(step, 4.0);
                assert!((seconds - 4.0 / 60.0).abs() < 1e-6, "{seconds}");
            } else {
                assert_eq!(engine, 0.0, "a held frame: the engine gets 0");
            }
        }
        assert_eq!(runs, [3, 7, 11, 15], "60 Hz under 4x");

        // Let go after three frames: one run, handed the game time since the last, then every 4th frame (F1).
        for _ in 0..3 {
            assert!(!frame(1.0, 240, 400, true).0);
        }
        let (run, engine, _) = frame(0.25, 240, 100, true);
        assert!(run && (engine - 3.25).abs() < 1e-5, "{run} {engine}");
        let next: Vec<bool> = (0..4).map(|_| frame(0.25, 240, 100, true).0).collect();
        assert_eq!(next, [false, false, false, true], "no run on the frames right after it");

        // Three short 4x frames, then a full 1x frame (F7): it runs, and both the engine and the music manager are
        // handed its step and all 3 pending, 4 (4/60 s).
        for _ in 0..3 {
            assert!(!frame(1.0, 240, 400, true).0);
        }
        let (run, engine, feed) = frame(1.0, 240, 100, true);
        assert!(run && (engine - 4.0).abs() < 1e-5, "{run} {engine}");
        let (step, seconds) = feed.expect("the music manager runs with the job");
        assert!((step - 4.0).abs() < 1e-5 && (seconds - 4.0 / 60.0).abs() < 1e-6, "{step} {seconds}");

        // A present that lands between the game's step and the sound job (F3): the game's step is the 4x frame's
        // (1, made from 1/60 s), the newest published pair already the next frame's at 1x (0.25/60 s). The gate takes
        // the pair the step was made from, 4x: a quarter of a 60th, held. (With the newest pair, 1x, the step 1 is a
        // whole 60th and the job would run.)
        assert!((0..8).any(|_| frame(1.0, 240, 400, true).0), "a run at 4x");
        crate::video::publish_step(bits(1.0 / 60.0), 240, 400);
        crate::video::publish_step(bits(0.25 / 60.0), 240, 100);
        fake::write(time + 0x10, &bits(1.0).to_le_bytes());
        let phase = |p: u64| {
            let mut regs = guest::Ctx::zeroed();
            regs.x[layout::SOUND_PHASE_REG] = p;
            run_site("sound.job", &mut regs) == 0
        };
        assert!(phase(0));
        assert!(!phase(1), "the step weighed at the multiplier it was made with");
        assert!(!phase(2));

        // A gap over 250 ms keeps the last step and its multiplier: the trigger let go meanwhile does not change the
        // frame's (F3). Held 4x up to a run, then the step 1 kept: still held to 60 Hz.
        assert!((0..8).any(|_| frame(1.0, 240, 400, true).0), "a run at 4x");
        crate::video::set_fast_forward_percent(100);
        assert!(!frame(1.0, 240, 100, false).0, "the kept step at the kept 4x: held");

        // A paced frame at the 60 cap with 4x held (a step just under 4): every frame runs, the game's step as it is,
        // as without Fast-forward (F2). The first one also hands what the 4x frames before it left owed.
        let (run, engine, _) = frame(3.999_9, 60, 400, true);
        assert!(run && engine >= 3.999_9, "{run} {engine}");
        for _ in 0..8 {
            let (run, engine, feed) = frame(3.999_9, 60, 400, true);
            assert!(run, "every frame at the 60 cap");
            assert_eq!(engine, 3.999_9);
            assert_eq!(feed.map(|f| f.0), Some(3.999_9));
        }
        crate::video::publish_step(0, 60, 100);
        assert!(sound_gate(0));
    }

    #[test]
    fn the_solver_steps_round_up_under_a_whole_step() {
        // (8 steps a 60 fps frame: 8 x 0.49 + 0.001 cut to 3 by the game, 4 here)
        let scaled = |step: f32| bits(step * 8.0 + 0.001);
        assert_eq!(solver_steps_rule(3, scaled(0.49), bits(8.0), true), 4);
        assert_eq!(solver_steps_rule(3, scaled(0.49), bits(8.0), false), 3, "a cap of 60");
        assert_eq!(solver_steps_rule(8, scaled(1.0), bits(8.0), true), 8, "a whole step: the game's");
        assert_eq!(solver_steps_rule(0, scaled(0.05), bits(4.0), true), 1, "at least 1");
        assert_eq!(solver_steps_rule(5, scaled(0.5), bits(8.0), true), 5, "never under the game's");
    }

    #[test]
    fn a_horse_step_of_the_whole_frame_is_not_slow_motion() {
        assert!(horse_whole_step_rule(bits(0.5), bits(0.5), true));
        assert!(!horse_whole_step_rule(bits(0.25), bits(0.5), true), "slow motion within the frame");
        assert!(!horse_whole_step_rule(bits(0.5), bits(0.5), false));
        assert!(!horse_whole_step_rule(bits(0.5), 0, true), "no time object");
        assert!(!horse_whole_step_rule(bits(1.0), bits(1.0), true), "60 fps: the game's test");
    }

    #[test]
    fn a_floor_carries_in_full_on_a_short_frame() {
        // (120 fps: 1/dt 120, step 0.5: 60, not slow)
        assert!(!floor_carry_slow_rule(bits(120.0), bits(0.5), true));
        assert!(floor_carry_slow_rule(bits(240.0), bits(0.5), true), "time slowed: the tenth");
        assert!(floor_carry_slow_rule(bits(120.0), bits(0.5), false));
        assert!(floor_carry_slow_rule(bits(120.0), 0, true));
    }

    #[test]
    fn a_backflip_gets_the_rest_of_its_takeoff_step() {
        assert!(takeoff_match(3.84, 3.85, 0.5));
        assert!(!takeoff_match(3.0, 3.85, 0.5), "not the takeoff's speed");
        assert!(!takeoff_match(3.84, 3.85, 1.0), "a 60 fps frame");
        let rest = takeoff_rest_speed(0.0, 3.84, 0.5, 0.5);
        assert!((rest - 3.84).abs() < 1e-6, "{rest}");
        assert_eq!(takeoff_rest_speed(3.5, 3.84, 0.5, 0.5), 3.5, "still rising: left");
    }

    #[test]
    fn a_driven_target_carries_last_updates_shortfall() {
        let mut st = DriveCarry::default();
        let body = 0x10_0000_1000;
        let mut target = [0.0, 1.0, 0.0];
        drive_carry(&mut st, body, 1, true, [0.0; 3], &mut target);
        assert_eq!(target, [0.0, 1.0, 0.0], "a climb starts from the game's own");
        // (the physics delivered 0.8 of it: the next target from there, with the 0.2 left carried)
        let mut target = [0.0, 1.8, 0.0];
        drive_carry(&mut st, body, 2, true, [0.0, 0.8, 0.0], &mut target);
        assert!((target[1] - 2.0).abs() < 1e-6, "{target:?}");
        let mut again = [0.0, 1.8, 0.0];
        drive_carry(&mut st, body, 2, true, [0.0, 0.8, 0.0], &mut again);
        assert_eq!(again, target, "run again: the target given, nothing carried twice");
        let mut gap = [0.0, 3.0, 0.0];
        drive_carry(&mut st, body, 9, true, [0.0, 2.0, 0.0], &mut gap);
        assert_eq!(gap, [0.0, 3.0, 0.0], "after a gap: the game's");
        let mut off = [f32::NAN, 0.0, 0.0];
        drive_carry(&mut st, body, 10, true, [0.0; 3], &mut off);
        assert!(off[0].is_nan(), "not a number: left as it is");
        assert_eq!(DriveCarry::from_words(&st.to_words()), st);
    }

    #[test]
    fn the_carry_is_at_most_three_moves() {
        let mut st = DriveCarry::default();
        let mut t = [0.0, 1.0, 0.0];
        drive_carry(&mut st, 1, 1, true, [0.0; 3], &mut t);
        // (held back by a wall: the body still at 0, this move 0.1)
        let mut t = [0.0, 0.1, 0.0];
        drive_carry(&mut st, 1, 2, true, [0.0; 3], &mut t);
        assert!((t[1] - 0.4).abs() < 1e-6, "{t:?}");
    }

    #[test]
    fn the_cloth_keeps_the_clock_below_60_fps() {
        assert_eq!(cloth_seconds_rule(bits(1.0 / 60.0), bits(3.3), true), bits((1.0f32 / 60.0) * 3.3));
        assert_eq!(cloth_seconds_rule(bits(1.0 / 60.0), bits(9.0), true), bits(1.0 / 60.0));
        // (below 60 fps whatever the mode above it)
        assert_eq!(cloth_seconds_rule(bits(1.0 / 60.0), bits(3.3), false), bits((1.0f32 / 60.0) * 3.3));
        for bad in [0.0, -1.0, f32::NAN, f32::INFINITY, 1.0] {
            assert_eq!(cloth_seconds_rule(bits(1.0 / 60.0), bits(bad), true), bits(1.0 / 60.0), "step {bad}");
        }
    }

    #[test]
    fn the_cloth_keeps_each_solve_a_60th_with_the_60_a_second_gate() {
        // HOS_FPS_CLOTH_60=1 (fine off): above 60 fps each solve stays a 60th, the gate solving at most 60 a second
        assert_eq!(cloth_seconds_rule(bits(1.0 / 60.0), bits(0.5), false), bits(1.0 / 60.0));
    }

    #[test]
    fn the_cloth_steps_by_the_frames_own_time_above_60_fps() {
        // A frame shorter than a 60th steps the cloth by that frame's time, not a whole 60th...
        let half = float(cloth_seconds_rule(bits(1.0 / 60.0), bits(0.5), true));
        assert_eq!(half, (1.0f32 / 60.0) * 0.5, "a frame of half a 60th stepped the cloth {} ms", half * 1000.0);
        // ...so a second of frames at 130 fps, each solved, steps the cloth one second, not 130/60 of one (#2987).
        let step = 60.0f32 / 130.0;
        let total: f32 = (0..130).map(|_| float(cloth_seconds_rule(bits(1.0 / 60.0), bits(step), true))).sum();
        assert!((total - 1.0).abs() < 1e-3, "130 frames at 130 fps stepped the cloth {total} s, not 1 s");
    }

    #[test]
    fn the_cloth_solves_once_a_60th_and_every_job_of_a_frame_alike() {
        let mut g = ClothGate::default();
        assert!(cloth_gate_step(&mut g, 10.25, 0.25, true, true), "the first frame");
        assert!(cloth_gate_step(&mut g, 10.25, 0.25, true, true), "its other job");
        assert!(!cloth_gate_step(&mut g, 10.5, 0.25, true, true));
        assert!(!cloth_gate_step(&mut g, 10.5, 0.25, true, true));
        assert!(cloth_gate_step(&mut g, 11.0, 0.25, true, true), "a whole 60th crossed");
        assert!(cloth_gate_step(&mut g, 2.0, 0.25, true, true), "a clock that went back");
        assert!(cloth_gate_step(&mut g, 2.25, 1.0, true, true), "a whole step");
        assert!(!g.have);
        assert!(cloth_gate_step(&mut g, f64::NAN, 0.25, true, true));
        assert_eq!(ClothGate::from_words(&[0, 0]), ClothGate::default());
        let held = ClothGate { clock: 3.5, solve: false, have: true };
        assert_eq!(ClothGate::from_words(&held.to_words()), held);
        // At ~130 FPS (step = 60/130), only frames that cross a whole 60th solve (#2987).
        let mut g130 = ClothGate::default();
        let step130 = 60.0f32 / 130.0;
        let solved: usize = (0..130)
            .filter(|i| cloth_gate_step(&mut g130, 10.0 + f64::from(*i) * f64::from(step130), step130, true, true))
            .count();
        assert_eq!(solved, 60, "130 FPS must solve cloth 60 times per 60th-clock second, not 130");
    }

    #[test]
    fn a_note_flag_read_again_before_the_job_ran_is_the_same_note() {
        let mut s = SongCue::default();
        assert!(song_cue_step(&mut s, true, 5, true));
        assert!(!song_cue_step(&mut s, true, 5, true), "the same run");
        assert!(song_cue_step(&mut s, true, 6, true), "the job ran: a new note");
        assert!(!song_cue_step(&mut s, false, 6, true));
        assert!(song_cue_step(&mut s, true, 6, false), "a cap of 60: the game's");
    }

    #[test]
    fn the_steering_rate_divides_only_for_a_step_under_one() {
        assert!(steer_divides(bits(0.5)));
        assert!(!steer_divides(bits(1.0)));
        assert!(!steer_divides(0));
        assert!(!steer_divides(bits(-0.5)), "a negative step's bits are above 1.0's");
    }

    /// One of f_808b5ff0's updates over a level heading at `yaw` with a held bank `up`: the turn toward `target` by the
    /// game's rate (0.14 of the angle a 60 fps frame), then the projection onto up's plane.
    fn navi_turn(yaw: f32, target: f32, up: [f32; 3], step: f32, timed: bool) -> f32 {
        let turned = yaw + 0.14 * step * (target - yaw);
        let level = [turned.sin(), 0.0, turned.cos()];
        let h = navi_heading_rule(level, up, step, timed).unwrap_or(level);
        let dot = h[0] * up[0] + h[1] * up[1] + h[2] * up[2];
        (h[0] - up[0] * dot).atan2(h[2] - up[2] * dot)
    }

    /// Navi's up vector banked as she was seen stuck: the heading at `yaw` swings 2.4 degrees a frame.
    fn navi_bank(yaw: f32) -> [f32; 3] {
        let (pitch, roll) = ((-9.76f32).to_radians(), (-14.54f32).to_radians());
        let (x, y, z) = (-roll.sin(), pitch.cos() * roll.cos(), pitch.sin() * roll.cos());
        [x * yaw.cos() + z * yaw.sin(), y, z * yaw.cos() - x * yaw.sin()]
    }

    #[test]
    fn navi_turns_as_far_in_a_second_at_144_fps_as_at_60() {
        // (her bank held as she was seen stuck, the target 34 degrees off)
        let start = 111.94f32.to_radians();
        let second = |fps: u16, timed: bool| {
            let step = 60.0 / f32::from(fps);
            (0..fps).fold(start, |yaw, _| navi_turn(yaw, start - 0.6, navi_bank(start), step, timed)).to_degrees()
        };
        let at_60 = second(60, false);
        for fps in [90, 120, 144, 165, 240] {
            let d = (second(fps, true) - at_60).abs();
            assert!(d < 1.0, "{fps} fps: {d} degrees from 60 fps's heading, {at_60}");
        }
        let game = second(144, false);
        assert!((game - at_60).abs() > 5.0, "the game's own at 144 fps ({game}) is off 60's ({at_60})");
    }

    #[test]
    fn navis_heading_is_the_games_at_a_whole_step_and_at_a_cap_of_60() {
        let (h, up) = ([0.6f32, 0.0, 0.8], [0.2f32, 0.96, 0.196]);
        assert_eq!(navi_heading_rule(h, up, 0.5, false), None, "a cap of 60");
        assert_eq!(navi_heading_rule(h, up, 1.0, true), None, "a 60 fps frame");
        assert_eq!(navi_heading_rule(h, up, 1.4, true), None, "a longer one");
        assert_eq!(navi_heading_rule(h, up, 0.0, true), None, "no step");
        assert_eq!(navi_heading_rule(h, up, f32::NAN, true), None);
        assert_eq!(navi_heading_rule([f32::NAN, 0.0, 1.0], up, 0.5, true), None);
        assert_eq!(navi_heading_rule([0.0; 3], up, 0.5, true), None, "no heading");
        assert_eq!(navi_heading_rule(h, [1.0, 0.0, 0.0], 0.5, true), None, "an up vector on its side");
        let got = navi_heading_rule(h, up, 0.5, true).expect("a short frame's");
        let dot = got[0] * up[0] + got[1] * up[1] + got[2] * up[2];
        assert!(dot.abs() < 1e-5, "in up's plane: {got:?}");
        let same = navi_heading_rule(h, [0.0, 1.0, 0.0], 0.5, true).expect("a short frame's");
        assert!(same.iter().zip(&h).all(|(a, b)| (a - b).abs() < 1e-5), "no bank: {same:?}");
    }

    /// Link's move in one 60 fps frame, running: a round number chosen for the model, not one read from the game. What
    /// matters is the shape: a short frame's move is the same fraction of it as the frame is of a 60 fps frame's.
    const LINK_RUN: f32 = 0.05;
    /// The distance parameter (+0x1c0) the distance is divided by: chosen for the model; what matters is that a running
    /// Link's 60 fps move is under it, so the speed is not capped at 1 and a shorter move gives a slower camera.
    const FOLLOW_PARAM: f32 = 0.2;
    /// The rest of the target speed: one factor standing for the parts of it that don't change with the step. Chosen for
    /// the model.
    const FOLLOW_GAIN: f32 = 0.05;

    /// The follow camera's target speed for a distance, in the shape of f_80644c80's (0x806473d8-0x806474a4).
    fn follow_target(dist: f32) -> f32 {
        FOLLOW_GAIN * (dist / FOLLOW_PARAM).min(1.0)
    }

    /// One update of a model of f_80644c80's state 3 while Link runs: the distance through the rule, the target speed
    /// from it, the speed (+0x1bc) eased toward it, and the yaw (+0x1a4) eased toward `heading` (degrees) by that speed.
    /// The eases have the game's shape, each already scaled by the step (an ease of 1 - k^step, a floor on the speed's
    /// rise proportional to the step, a clamp proportional to the step), so the distance is the one input that isn't;
    /// their coefficients are chosen for the model, not the game's.
    fn follow_update(speed: &mut f32, yaw: &mut f32, heading: f32, step: f32, timed: bool) {
        let dist = f32::from_bits(follow_distance_rule((LINK_RUN * step).to_bits(), step, timed));
        let target = follow_target(dist);
        let curve = (*speed / (0.5 * target)).clamp(0.0, 1.0);
        let mut d = (target - *speed) * (1.0 - 0.99f32.powf(step));
        let least = 0.0005 * step * curve;
        if d > 0.0 && d < least {
            d = least;
        }
        *speed = (*speed + d.clamp(-5.0 * step, 5.0 * step)).min(target);
        let rate = 1.0 - (1.0 - *speed).powf(0.5);
        let mut angle = heading - *yaw;
        angle -= 360.0 * ((angle + 180.0) / 360.0).floor();
        *yaw += angle * (1.0 - (1.0 - rate).powf(step));
    }

    /// The degrees the camera turns in a second toward a heading 90 degrees off, from `speed`.
    fn follow_second(fps: u16, timed: bool, speed: f32) -> f32 {
        let step = 60.0 / f32::from(fps);
        let (mut speed, mut yaw) = (speed, 0.0);
        for _ in 0..fps {
            follow_update(&mut speed, &mut yaw, 90.0, step, timed);
        }
        yaw
    }

    #[test]
    fn the_camera_turns_behind_link_as_fast_above_60_fps_as_at_60() {
        // (Link running for a while: the speed at 60 fps's target; and Link starting to run, the speed from 0)
        for start in [follow_target(LINK_RUN), 0.0] {
            let at_60 = follow_second(60, false, start);
            for fps in [90, 120, 144, 240] {
                let got = follow_second(fps, true, start);
                let d = (got - at_60).abs();
                assert!(d < 1.0, "{fps} fps from {start}: {got} degrees in a second, 60 fps's {at_60}");
            }
        }
        // (the game's own distance at 120 fps: half the move, half the target, the speed held at it)
        let running = follow_target(LINK_RUN);
        let (at_60, game) = (follow_second(60, false, running), follow_second(120, false, running));
        assert!(game < 0.7 * at_60, "the game's own at 120 fps: {game} degrees, 60 fps's {at_60}");
    }

    #[test]
    fn the_follow_distance_is_the_games_at_a_whole_step_and_at_a_cap_of_60() {
        let d = bits(0.025);
        assert_eq!(follow_distance_rule(d, 0.5, false), d, "a cap of 60");
        assert_eq!(follow_distance_rule(d, 1.0, true), d, "a 60 fps frame");
        assert_eq!(follow_distance_rule(d, 2.0, true), d, "a longer one");
        assert_eq!(follow_distance_rule(d, 0.0, true), d, "no step");
        assert_eq!(follow_distance_rule(d, -0.5, true), d);
        assert_eq!(follow_distance_rule(d, f32::NAN, true), d);
        assert_eq!(follow_distance_rule(0, 0.5, true), 0, "Link standing");
        assert_eq!(follow_distance_rule(bits(f32::NAN), 0.5, true), bits(f32::NAN));
        assert_eq!(follow_distance_rule(d, 0.5, true), bits(0.05), "a short frame's: a 60 fps frame's move");
        assert_eq!(follow_distance_rule(d, 0.25, true), bits(0.1));
    }

    #[test]
    fn the_follow_speed_callback_gives_the_divide_a_60_fps_frames_move() {
        let _live = live();
        use crate::engine::run_site;
        use crate::locations;
        use host_sys::fake;

        // (the time slot, its object and the time it points to, where frame_step_bits reads the step: made-up addresses)
        let (slot, object, time) = (0x8900_0000, 0x8900_1000, 0x8900_2000);
        fake::reset();
        locations::fake::reset();
        locations::fake::set(Location::time_slot, slot);
        fake::map(slot, 8);
        fake::map(object, 8);
        fake::map(time, 0x20);
        fake::write_u64(slot, object);
        fake::write_u64(object, time);
        let seconds = ValueId::by_name("frame.seconds").expect("the frame.seconds value");

        // The registered callback at the site, after the square root (s0, the rest of q0 zero as fsqrt leaves it) and
        // before the divide by s4: what s0 holds for the divide. The other registers are the game's.
        let run = |step: f32, timed: bool| {
            fake::write(time + 0x10, &bits(step).to_le_bytes());
            rules::set_value(seconds, if timed { u64::from(bits(1.0 / 120.0)) } else { 0 });
            let mut regs = guest::Ctx::zeroed();
            regs.vreg[0] = [u64::from(bits(0.025)), 0];
            regs.vreg[4] = [u64::from(bits(FOLLOW_PARAM)), 0];
            regs.vreg[10] = [u64::from(bits(step)), 0];
            assert_eq!(run_site("camera.followSpeed", &mut regs), 0, "a data site: the game's code goes on");
            assert_eq!((regs.vreg[0][0] >> 32, regs.vreg[0][1]), (0, 0), "q0 past s0 as fsqrt left it");
            assert_eq!(regs.vreg[4][0], u64::from(bits(FOLLOW_PARAM)), "s4 untouched");
            assert_eq!(regs.vreg[10][0], u64::from(bits(step)), "s10 untouched");
            f32::from_bits(regs.vreg[0][0] as u32)
        };
        let short = run(0.5, true);
        let (whole, longer, untimed) = (run(1.0, true), run(2.0, true), run(0.5, false));
        rules::set_value(seconds, 0);
        assert_eq!(short, 0.05, "a short timed frame: the divide takes a 60 fps frame's move");
        assert_eq!(whole, 0.025, "a 60 fps frame: the game's distance");
        assert_eq!(longer, 0.025, "a longer frame: the game's distance");
        assert_eq!(untimed, 0.025, "a cap of 60: the game's distance");
    }

    #[test]
    fn every_callback_names_a_site_of_the_def() {
        for (site, _) in ENGINE_CALLBACKS {
            assert!(game_sites::SiteId::by_name(site).is_some(), "{site}");
        }
    }
}
