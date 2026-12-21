//! The menu's request from the time the game is asked until it has chosen a slot. Meanwhile the game's save job may
//! pass the waits that would hold it (for a fresh recovery position, for the end of the pause), the slot it chooses
//! is checked, and the game's own chooser, which can take a second manual save, is kept away.
//!
//! The save job has one pending bit. A request the game makes in between shares it (`shared`): then nothing of the
//! job is undone here, only the menu's exceptions end.
use std::cell::Cell;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, MutexGuard};

use super::{START_TIMEOUT_NS, Why, manager};
use crate::flags::GameData;
use crate::layout::session::{SAVE_JOB_BUSY, SAVE_JOB_FLAGS, SAVE_JOB_PENDING, SAVE_JOB_STAGE, SAVE_JOB_STATE};
use crate::pause::PauseType;

/// The job's stage while the chooser runs. The game calls the chooser again every frame while it stays there, and
/// refuses every later save.
const STAGE_CHOOSING: u8 = 2;

// (the mount's callback can run under a file system lock: it must not take the request's)
static EPOCH: AtomicU64 = AtomicU64::new(0);

/// The writable save mount changed: a permit of before ends, even when the same folder is mounted again.
pub fn mount_changed() {
    EPOCH.fetch_add(1, Ordering::AcqRel);
}

/// The game releases the pause type of that name hash.
pub(crate) fn pause_release(hash: u32) {
    if hash == crate::flags::hash(b"GamePause") {
        EPOCH.fetch_add(1, Ordering::AcqRel);
    }
}

fn epoch() -> u64 {
    EPOCH.load(Ordering::Acquire)
}

#[derive(Debug, PartialEq)]
enum Context {
    /// The pause menu is up, and Link has not updated since.
    Paused { seen: i64 },
    /// Play goes on with the same Link. A vase and the floor beside it report the same movement: like System Save,
    /// the game then uses its last recovery point.
    Gameplay { actor: u64 },
}

/// What lets the menu's request pass the game's waits, while the game stays as it was when the player asked.
#[derive(Debug, PartialEq)]
pub(super) struct Permit {
    context: Context,
    epoch: u64,
    mount: u64,
    data: GameData,
    map: String,
    deadline: i64,
}

impl Permit {
    /// A permit for the moment, `None` when the game cannot tell enough of it.
    pub(super) fn now(paused: bool, now: i64) -> Option<Self> {
        let context = if paused {
            Context::Paused { seen: crate::player::seen_ns()? }
        } else {
            Context::Gameplay { actor: crate::player::now_actor_copied()? }
        };
        let data = GameData::current()?;
        let map = crate::state::map(data).filter(|s| !s.is_empty())?;
        let (epoch, mount) = (epoch(), host_sys::files::save_mount());
        let permit = Self { context, epoch, mount, data, map, deadline: now.saturating_add(START_TIMEOUT_NS) };
        permit.holds(now).then_some(permit)
    }

    fn holds(&self, now: i64) -> bool {
        now < self.deadline
            && host_sys::files::save_mount() == self.mount
            && GameData::current() == Some(self.data)
            && crate::state::loading(self.data) == Some(false)
            && crate::state::map(self.data).as_ref() == Some(&self.map)
            && match self.context {
                Context::Paused { seen } => {
                    crate::pause::types() == Some(PauseType::Game.bit())
                        && crate::player::seen_ns() == Some(seen)
                        && crate::menus::manual_save_confirmation() == Some(false)
                }
                Context::Gameplay { actor } => {
                    crate::pause::types() == Some(0)
                        && crate::state::event() == Some(false)
                        && !crate::video::movie_playing()
                        && crate::player::now_actor_copied() == Some(actor)
                }
            }
            && self.epoch == epoch()
    }
}

struct Request {
    job: u64,
    /// Asked while the pause menu was up: it then needs its permit throughout.
    paused: bool,
    permit: Option<Permit>,
    /// The scheduler passed one of its waits for the permit this time round.
    passed: bool,
    /// The game asked for a save of its own since: the job is no longer the menu's alone.
    shared: bool,
    /// Why the game will not make it.
    refused: Option<Why>,
    chosen: bool,
}

impl Request {
    /// The permit still holds. Once it does not, it never does again.
    fn permitted(&mut self) -> bool {
        self.permit.take_if(|p| !p.holds(host_sys::time::now_ns()));
        self.permit.is_some()
    }

    /// The request needs a permit it no longer has.
    fn revoked(&mut self) -> bool {
        (self.paused || self.passed) && !self.permitted()
    }

    fn revoke(&mut self) {
        let why = if self.paused {
            if crate::menus::manual_save_confirmation() == Some(true) {
                host_sys::log::info("save now: the game's Save confirmation is open");
            }
            Why::Paused
        } else {
            super::other("the game moved on before it chose a slot")
        };
        self.withdraw(why);
    }

    /// Nothing will be written for the request: what the mods' storage kept for it is dropped.
    fn withdraw(&mut self, why: Why) {
        self.refused = Some(why);
        crate::session::save_withdrawn();
    }

    /// The job back to idle from the chooser's stage. The scheduler clears the pending bit itself when the chooser
    /// returns.
    fn leave_chooser(&self) -> bool {
        SAVE_JOB_STAGE.read(self.job) == Some(STAGE_CHOOSING) && SAVE_JOB_STAGE.write(self.job, 0)
    }
}

static REQUEST: Mutex<Option<Request>> = Mutex::new(None);

thread_local! {
    static SUBMITTING: Cell<bool> = const { Cell::new(false) };
}

fn lock() -> MutexGuard<'static, Option<Request>> {
    crate::lock(&REQUEST)
}

/// The menu's request, while the game has yet to choose its slot.
fn waiting(slot: &mut Option<Request>) -> Option<&mut Request> {
    slot.as_mut().filter(|r| !r.chosen && r.refused.is_none())
}

fn waiting_on(slot: &mut Option<Request>, job: u64) -> Option<&mut Request> {
    waiting(slot).filter(|r| r.job == job)
}

/// The menu asks for a save of `job`.
pub(super) fn open(job: u64, paused: bool, permit: Option<Permit>) {
    *lock() = Some(Request { job, paused, permit, passed: false, shared: false, refused: None, chosen: false });
}

/// The request never reached the game.
pub(super) fn close() {
    *lock() = None;
    crate::session::save_withdrawn();
}

/// `ask` run with the save request it makes known as the menu's.
pub(super) fn submitting<T>(ask: impl FnOnce() -> T) -> T {
    SUBMITTING.set(true);
    let result = ask();
    SUBMITTING.set(false);
    result
}

/// A save is about to be asked of the job (`save.request`, and the game's other places that set its pending bit), the
/// menu's included. Before the bit is set: a job found the menu's alone under the lock can still be undone.
pub(crate) fn requested() {
    if !SUBMITTING.get()
        && let Some(r) = waiting(&mut lock())
    {
        r.shared = true;
    }
}

/// Whether the game dropped the request before it chose a slot: a scene change, or a restriction of its own.
pub(super) fn discarded() -> bool {
    waiting(&mut lock()).is_some_and(|r| manager::job_idle(r.job))
}

/// Why the request was refused here.
pub(super) fn refusal() -> Option<Why> {
    lock().as_ref().and_then(|r| r.refused)
}

/// The scheduler is about to wait: `true` lets the menu's request pass. `readiness` is the wait for a fresh recovery
/// position, else the one for the end of a pause.
pub(crate) fn pause_allow(job: u64, readiness: bool) -> bool {
    let mut slot = lock();
    let Some(r) = waiting_on(&mut slot, job) else { return false };
    let allowed = (readiness || r.paused) && r.permitted();
    r.passed |= allowed;
    allowed
}

/// The scheduler before its waits, then (`late`) before it calls the chooser. `true` ends its update here: the
/// request's permit has ended.
pub(crate) fn pause_wait(job: u64, late: bool) -> bool {
    let mut slot = lock();
    let Some(r) = waiting_on(&mut slot, job) else { return false };
    if !late {
        r.passed = false;
    }
    if !r.revoked() {
        return false;
    }
    if r.shared {
        // The game's own request waits on as it would have.
        return r.passed;
    }
    // The game drops a request here in the same way, at the same point of the same function (a scene change, a
    // restriction): it clears the bit with the job at stage zero, before any capture or file.
    if SAVE_JOB_STATE.read(job).map(|s| s & SAVE_JOB_BUSY) == Some(u16::from(SAVE_JOB_PENDING) << 8)
        && let Some(flags) = SAVE_JOB_FLAGS.read(job)
        && SAVE_JOB_FLAGS.write(job, flags & !SAVE_JOB_PENDING)
    {
        r.revoke();
    }
    true
}

/// Whether the slot the game chooses for `job` is the menu's request's.
#[must_use]
pub fn choosing(job: u64) -> bool {
    waiting_on(&mut lock(), job).is_some()
}

/// The chooser found no safe slot for `job`. True when the request was the menu's alone and is withdrawn. Otherwise the
/// caller gives the game's own answer, "no slot".
pub fn declined(job: u64) -> bool {
    let mut slot = lock();
    let Some(r) = waiting_on(&mut slot, job) else { return false };
    if r.shared {
        r.refused = Some(Why::NoSlot);
        return false;
    }
    r.withdraw(Why::NoSlot);
    r.leave_chooser()
}

/// The chooser has a safe slot for `job`, which `store` writes into it (no call into the game: the request stays
/// locked). False when it was not stored.
#[must_use]
pub fn chosen(job: u64, store: impl FnOnce() -> bool) -> bool {
    let mut slot = lock();
    let Some(r) = waiting_on(&mut slot, job) else { return store() };
    if !r.shared && r.revoked() {
        r.revoke();
        r.leave_chooser();
        return false;
    }
    r.chosen = store();
    r.chosen
}

/// A save job, and a playthrough a permit can be made in.
#[cfg(test)]
pub(super) mod fixture {
    use super::*;
    use crate::flags::FlagKind;
    use crate::layout::state::{FLAG_CURRENT_BANC, FLAG_LOADING_BANC};
    use crate::locations::{Location, fake as locations};
    use host_sys::fake;

    pub(in super::super) const JOB: u64 = 0x8600_0100;
    pub(super) const MAP: u64 = JOB + 0x4000;
    const SCREEN_REF: u64 = JOB + 0x7000;
    const SCREEN_MGR: u64 = SCREEN_REF + 0x20;
    const SCREEN_ARRAY: u64 = SCREEN_REF + 0x80;
    const CONFIRM: u64 = SCREEN_REF + 0x100;

    /// A native screen in the game's live directory.
    pub(super) fn screen(vtable: u64, mode: u32) {
        fake::write_u64(SCREEN_ARRAY, if vtable == 0 { 0 } else { CONFIRM });
        fake::write_u64(CONFIRM, vtable);
        fake::write_u32(CONFIRM + crate::layout::menus::SAVE_CONFIRM_MODE.offset(), mode);
    }

    /// The tests share the one request.
    pub(in super::super) static SERIAL: Mutex<()> = Mutex::new(());

    /// The game paused in a field, the job idle and no request made.
    pub(in super::super) fn idle() {
        const DATA: u64 = JOB + 0x1000;
        *lock() = None;
        crate::pause::tests::hold(b"GamePause");
        fake::map(JOB, 32);
        locations::set(Location::flags_manager, DATA - 16);
        fake::map(DATA - 16, 0x5000);
        fake::write_u64(DATA - 16, DATA - 8);
        fake::write_u64(DATA - 8, DATA);
        for (kind, key, table) in
            [(FlagKind::Bool, FLAG_LOADING_BANC, DATA + 0x1000), (FlagKind::Text, FLAG_CURRENT_BANC, DATA + 0x2000)]
        {
            let c = kind.container();
            fake::write_u32(DATA + c.at + 8, 1);
            fake::write_u64(DATA + c.at + 16, table + 64);
            fake::write_u64(DATA + c.at + 24, table);
            fake::write_u32(DATA + c.at + 36, 1);
            fake::write_u32(table, key);
            if kind == FlagKind::Text {
                fake::write_u64(table + 64 + c.value, MAP);
                fake::write(MAP, b"field");
            }
        }
        fake::map(SCREEN_REF, 0x500);
        locations::set(Location::saves_screenMgrRef, SCREEN_REF);
        fake::write_u64(SCREEN_REF, SCREEN_REF + 8);
        fake::write_u64(SCREEN_REF + 8, SCREEN_MGR);
        fake::write_u32(SCREEN_MGR + crate::layout::menus::SCREEN_MGR_COUNT.offset(), 1);
        fake::write_u64(SCREEN_MGR + crate::layout::menus::SCREEN_MGR_SCREENS.offset(), SCREEN_ARRAY);
        screen(0, 0);
        fake::set_now(1);
        crate::player::seen(DATA);
    }
}

#[cfg(test)]
mod tests {
    use super::fixture::{JOB, MAP, SERIAL, idle, screen};
    use super::*;
    use host_sys::fake;

    const PENDING: u16 = 0x8100;
    const CHOOSING: u16 = 0x8102;

    fn state() -> u16 {
        SAVE_JOB_STATE.read(JOB).unwrap()
    }

    fn set(state: u16) {
        assert!(SAVE_JOB_STATE.write(JOB, state));
    }

    /// The menu's request made while paused, the job asked for it.
    fn paused() {
        idle();
        open(JOB, true, Some(Permit::now(true, 1).expect("a permit")));
        set(PENDING);
    }

    /// The menu's request made in play.
    fn playing(permit: bool) {
        idle();
        open(JOB, false, permit.then(|| Permit::now(true, 1).expect("a permit")));
        set(PENDING);
    }

    fn release() {
        pause_release(crate::flags::hash(b"GamePause"));
    }

    #[test]
    fn a_paused_request_passes_both_waits_to_its_slot() {
        let _alone = crate::lock(&SERIAL);
        paused();
        assert!(!pause_wait(JOB, false));
        assert!(pause_allow(JOB, true) && pause_allow(JOB, false));
        assert!(!pause_wait(JOB, true));
        set(CHOOSING);
        assert!(choosing(JOB) && !choosing(JOB + 8));
        assert!(chosen(JOB, || true));
        assert!(!choosing(JOB) && !discarded());
        assert_eq!(refusal(), None);
    }

    #[test]
    fn a_request_in_play_waits_for_the_end_of_a_pause() {
        let _alone = crate::lock(&SERIAL);
        playing(true);
        assert!(pause_allow(JOB, true), "a ladder: the last recovery point is used");
        assert!(!pause_allow(JOB, false));
        assert!(!pause_allow(JOB + 8, true), "another job");
    }

    #[test]
    fn a_native_manual_confirmation_blocks_power_save_until_it_closes() {
        let _alone = crate::lock(&SERIAL);
        idle();
        screen(crate::layout::menus::SAVE_CONFIRM_VTABLE, 0); // SystemSaveLoad_00 in Save mode.
        assert!(Permit::now(true, 1).is_none(), "a manual confirmation already owns the prepared caption");
        screen(crate::layout::menus::SAVE_CONFIRM_VTABLE, 1);
        assert!(Permit::now(true, 1).is_some(), "the load confirmation has no manual caption");
        screen(0x84c0_eba0, 0);
        assert!(Permit::now(true, 1).is_some(), "the save list can still be open");
        screen(0, 0);
        assert!(Permit::now(true, 1).is_some(), "the native dialog has closed");
        crate::locations::fake::set(crate::locations::Location::saves_screenMgrRef, 0);
        assert!(Permit::now(true, 1).is_none(), "an unreadable directory cannot rule out a confirmation");
    }

    #[test]
    fn a_revoked_request_leaves_the_job_free_for_the_next_save() {
        let _alone = crate::lock(&SERIAL);
        for change in ["confirmation", "release", "mount", "player", "map", "timeout", "pause"] {
            for late in [false, true] {
                paused();
                if late {
                    assert!(!pause_wait(JOB, false) && pause_allow(JOB, true) && pause_allow(JOB, false));
                }
                match change {
                    "confirmation" => screen(crate::layout::menus::SAVE_CONFIRM_VTABLE, 0),
                    "release" => release(),
                    "mount" => mount_changed(),
                    "player" => {
                        fake::advance(1);
                        crate::player::seen(JOB);
                    }
                    "map" => fake::write(MAP, b"other"),
                    "timeout" => fake::advance(START_TIMEOUT_NS),
                    _ => crate::pause::tests::set_count(0, 0),
                }
                assert!(!pause_allow(JOB, true), "{change}");
                assert!(pause_wait(JOB, late), "{change}");
                assert_eq!((state(), refusal()), (0x8000, Some(Why::Paused)), "{change}: only the pending bit goes");
                assert!(!discarded() && !choosing(JOB));
                // A normal save after it has the scheduler to itself.
                set(PENDING);
                assert!(!pause_wait(JOB, false) && !pause_allow(JOB, false) && !pause_wait(JOB, true));
                assert_eq!(state(), PENDING);
            }
        }
    }

    #[test]
    fn a_choice_after_the_pause_or_manual_confirmation_is_not_stored() {
        let _alone = crate::lock(&SERIAL);
        for confirmation in [false, true] {
            paused();
            assert!(!pause_wait(JOB, true));
            set(CHOOSING);
            if confirmation {
                screen(crate::layout::menus::SAVE_CONFIRM_VTABLE, 0);
            } else {
                release();
            }
            assert!(!chosen(JOB, || panic!("a revoked request stored a slot")));
            assert_eq!((state(), refusal()), (PENDING, Some(Why::Paused)));
        }
    }

    #[test]
    fn play_that_moved_on_past_a_bypassed_wait_revokes_the_request() {
        let _alone = crate::lock(&SERIAL);
        playing(true);
        assert!(!pause_wait(JOB, false) && pause_allow(JOB, true));
        mount_changed();
        assert!(pause_wait(JOB, true));
        assert_eq!((state(), refusal()), (0x8000, Some(Why::Other)));
        // (one that needed no bypass is an ordinary autosave: it stays)
        playing(true);
        mount_changed();
        assert!(!pause_wait(JOB, false) && !pause_allow(JOB, true) && !pause_wait(JOB, true));
        assert_eq!((state(), refusal()), (PENDING, None));
    }

    #[test]
    fn a_request_without_a_slot_never_reaches_the_game_s_chooser() {
        let _alone = crate::lock(&SERIAL);
        for make in [paused as fn(), || playing(true), || playing(false)] {
            make();
            set(CHOOSING);
            assert!(declined(JOB));
            assert_eq!((state(), refusal()), (PENDING, Some(Why::NoSlot)), "the job would run the chooser again");
        }
    }

    #[test]
    fn a_save_of_the_game_s_own_outlives_the_menu_s_request() {
        let _alone = crate::lock(&SERIAL);
        // Before the chooser: it waits on, as it would have without the menu's.
        paused();
        requested();
        assert!(!pause_wait(JOB, false) && pause_allow(JOB, true));
        release();
        assert!(!pause_allow(JOB, false));
        assert!(pause_wait(JOB, true), "the wait the menu's request passed stands again");
        assert_eq!(state(), PENDING);
        assert!(!pause_wait(JOB, false) && !pause_allow(JOB, true) && !pause_wait(JOB, true));
        assert!(choosing(JOB), "its slot is still checked for the menu's request");
        // In the chooser: it gets its own answer.
        set(CHOOSING);
        assert!(!declined(JOB));
        assert_eq!((state(), refusal()), (CHOOSING, Some(Why::NoSlot)));
    }

    #[test]
    fn the_menu_s_own_request_is_no_competitor() {
        let _alone = crate::lock(&SERIAL);
        idle();
        open(JOB, true, Some(Permit::now(true, 1).unwrap()));
        submitting(requested);
        set(PENDING);
        release();
        assert!(pause_wait(JOB, false));
        assert_eq!(state(), 0x8000);
    }

    #[test]
    fn a_request_the_game_drops_is_seen() {
        let _alone = crate::lock(&SERIAL);
        paused();
        assert!(!discarded());
        set(0x8000);
        assert!(discarded());
        close();
        assert!(!discarded());
    }
}
