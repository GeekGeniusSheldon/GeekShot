use super::request::fixture::{JOB, SERIAL, idle};
use super::*;
use crate::locations::{Location, fake as locations};
use host_sys::{call::CallResult, fake};

fn saves(begun: u64, done: u64, done_ns: i64) -> SaveProgress {
    SaveProgress { begun, writing: false, done, done_ns, ..SaveProgress::default() }
}

/// The game takes the request at `now`.
fn tell(s: &mut SaveRequest, now: i64, p: SaveProgress) {
    let wait =
        Wait { before: p.begun, failures: 0, mount: 0, hold: now + START_TIMEOUT_NS, until: now + CONFIRM_TIMEOUT_NS };
    s.step(Seen { now, saves: p, ..Seen::default() }, || Ok(wait));
}

fn told(s: &mut SaveRequest, begun: u64) {
    tell(s, 0, saves(begun, 0, 0));
}

/// A frame with the mods' data of every save stored.
fn look(s: &mut SaveRequest, now: i64, p: SaveProgress) {
    see(s, Seen { now, saves: p, storage: stored(p.done), ..Seen::default() });
}

fn stored(write: u64) -> StorageReceipt {
    StorageReceipt { write, idle: true, failures: 0 }
}

fn see(s: &mut SaveRequest, seen: Seen) {
    s.step(seen, || unreachable!());
}

/// The exit asked for and the game told, its write 1 committed at 1.
fn exit(intent: Intent) -> SaveRequest {
    let mut s = SaveRequest::default();
    s.ask(intent);
    told(&mut s, 0);
    s
}

#[test]
fn a_refused_request_fails_and_says_why() {
    let reasons = [
        (Why::Other, ""),
        (Why::Title, "title"),
        (Why::Loading, "loading"),
        (Why::Cutscene, "cutscene"),
        (Why::Paused, "paused"),
        (Why::StartTimedOut, "busy"),
        (Why::Pending, "pending"),
        (Why::NoSlot, "no_slot"),
        (Why::Restricted, "restricted"),
        (Why::Unconfirmed, "unconfirmed"),
        (Why::ModStorageFailed, "mod_storage_failed"),
        (Why::PublishedUnconfirmed, "published_unconfirmed"),
    ];
    assert_eq!(reasons.len(), WHYS.len());
    for (code, (why, name)) in reasons.into_iter().enumerate() {
        assert_eq!(why as usize, code);
        let mut s = SaveRequest::default();
        s.ask(Intent::Save);
        s.step(Seen::default(), || Err(why));
        assert_eq!((s.state(), WHYS[usize::from(s.why())]), (3, name));
    }
    for (failure, why) in [
        (Failure::Pending, Why::Pending),
        (Failure::Restricted, Why::Restricted),
        (Failure::Event, Why::Cutscene),
        (Failure::NoSlot("full"), Why::NoSlot),
        (Failure::Unavailable("no manager"), Why::Other),
    ] {
        assert_eq!(Why::from(failure), why);
    }
}

#[test]
fn a_request_the_game_will_not_make_fails_at_once() {
    for why in [Why::NoSlot, Why::Paused, Why::Restricted, Why::Other] {
        let mut s = exit(Intent::SaveThenExit);
        see(&mut s, Seen { now: 1, ended: Some(why), ..Seen::default() });
        assert_eq!(s.at, At::Failed(why));
        look(&mut s, 2, saves(1, 1, 2));
        assert_eq!(s.at, At::Failed(why), "a later save must not trigger the exit");
    }
}

#[test]
fn a_save_waits_for_the_mods_data() {
    for intent in [Intent::Save, Intent::SaveThenExit] {
        let seen = |now, storage| Seen { now, saves: saves(1, 1, 1), storage, ..Seen::default() };
        let mut s = exit(intent);
        see(&mut s, seen(2, stored(0)));
        see(&mut s, seen(3, StorageReceipt { idle: false, ..stored(1) }));
        assert!(s.awaiting_result(), "the commit not handled, then its files not written");
        see(&mut s, seen(4, stored(1)));
        assert_eq!(s.at, At::Saved);

        let mut s = exit(intent);
        see(&mut s, seen(2, StorageReceipt { failures: 1, ..stored(1) }));
        assert_eq!(s.at, At::Failed(Why::ModStorageFailed));

        let mut s = exit(intent);
        see(&mut s, seen(CONFIRM_TIMEOUT_NS, stored(0)));
        assert_eq!(s.at, At::Failed(Why::PublishedUnconfirmed));
    }
}

#[test]
fn an_exit_is_never_made_after_its_deadline() {
    for (intent, at) in [(Intent::Save, At::Saved), (Intent::SaveThenExit, At::Failed(Why::PublishedUnconfirmed))] {
        let mut s = exit(intent);
        look(&mut s, CONFIRM_TIMEOUT_NS + 1, saves(1, 1, 1));
        assert_eq!(s.at, at);
    }
}

#[test]
fn another_save_folder_never_answers_the_request() {
    let mut s = exit(Intent::SaveThenExit);
    see(&mut s, Seen { now: 1, saves: saves(1, 1, 1), storage: stored(1), mount: 2, ended: None });
    assert_eq!(s.at, At::Failed(Why::Other));
}

#[test]
fn the_status_carries_the_reason() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    s.step(Seen::default(), || Err(Why::Cutscene));
    publish(&s);
    assert_eq!(status(), (1, "failed", "cutscene"));
    s.ask(Intent::Save);
    publish(&s);
    assert_eq!(status(), (2, "saving", ""), "a new request has no reason yet");
}

/// A save manager at `MANAGER`, its job `request::fixture`'s.
fn manager() -> u64 {
    const PTR: u64 = 0x8700_0000;
    const MANAGER: u64 = PTR + 0x100;
    idle();
    fake::map(PTR, 0x1000);
    fake::set_own_sp(Some(PTR + 0x800));
    locations::set(Location::saves_managerHolder, PTR);
    fake::write_u64(PTR, PTR + 8);
    fake::write_u64(PTR + 8, PTR + 16);
    fake::write_u64(MANAGER + 0x130, JOB);
    for (at, addr, x0) in [
        (Location::saves_managerOf, PTR + 0x400, MANAGER),
        (Location::saves_pausedReady, PTR + 0x410, 1),
        (Location::saves_safetyManager, PTR + 0x420, PTR + 0x80),
    ] {
        locations::set(at, addr);
        fake::add_function(addr, move |_| CallResult { x0, ..CallResult::default() });
    }
    MANAGER
}

#[test]
fn a_script_grant_waits_for_the_save_job_before_the_progress_file_opens() {
    use crate::items::{GiveError, Given, give, tests::fake_pouch_here};
    let _alone = lock(&SERIAL);
    manager();
    let calls = std::rc::Rc::new(std::cell::Cell::new(0));
    let seen = calls.clone();
    fake_pouch_here(|_| 0, move |_| seen.set(seen.get() + 1));
    let main = game_sites::MainThread::for_tests();
    let mut delay = Default::default();
    let mut deliver = || give(&main, "Item_Boomerang", 1, 1, &mut delay);
    fake::set_now(0);
    // No save request or file-open notification. The job alone knows the
    // game has begun a save. The grant must not enter the live pouch.
    fake::write(JOB + 4, &[5]);
    assert_eq!(deliver(), Err(GiveError::NotNow), "progress already copied");
    let warnings = || fake::log_lines().iter().filter(|(_, s)| s.contains("save manager still delaying")).count();
    let before = warnings();
    for seconds in [1, 5, 6, 12] {
        fake::set_now(seconds * 1_000_000_000);
        assert_eq!(deliver(), Err(GiveError::NotNow), "busy job outlives the request timeout");
        assert_eq!(warnings(), before + usize::from(seconds >= 5), "one warning after five seconds");
    }
    fake::set_now(0);
    fake::write(JOB + 4, &[0, 1]);
    assert_eq!(deliver(), Err(GiveError::NotNow), "job pending");
    fake::write(JOB + 5, &[0]);
    fake::add_function(0x8700_0410, |_| CallResult::default());
    assert_eq!(deliver(), Err(GiveError::NotNow), "writer busy");
    assert_eq!(calls.get(), 0);
    fake::add_function(0x8700_0410, |_| CallResult { x0: 1, ..CallResult::default() });
    assert!(matches!(deliver(), Ok(Given::Taken(_))));
    assert_eq!(calls.get(), 1);
}

#[test]
fn only_an_idle_save_manager_is_ready() {
    let _alone = lock(&SERIAL);
    let manager = manager();
    let ready = || ready_manager(&mut call::OwnThread);
    assert_eq!(ready(), Ok(manager));
    // (its own answer leaves out a request its job has not begun)
    fake::write(JOB + 5, &[1]);
    assert_eq!(ready(), Err(Failure::Pending));
    fake::write(JOB + 5, &[0x10]);
    assert_eq!(ready(), Ok(manager), "the same-place rule is no request");
    fake::write(JOB + 4, &[5]);
    assert_eq!(ready(), Err(Failure::Pending));
    fake::write(JOB + 4, &[0]);
    fake::add_function(0x8700_0410, |_| CallResult::default());
    assert_eq!(ready(), Err(Failure::Pending), "a write not finished");
}

#[test]
fn a_restriction_the_game_cannot_tell_is_never_taken_for_none() {
    let _alone = lock(&SERIAL);
    manager();
    let mut caller = call::OwnThread;
    assert_eq!(restricted(&mut caller), None);
    assert!(manager::check_safety(&mut caller).is_err());
    locations::set(Location::saves_restricted, 0x8700_0430);
    for blocked in [true, false] {
        fake::add_function(0x8700_0430, move |_| CallResult { x0: u64::from(blocked), ..CallResult::default() });
        assert_eq!(restricted(&mut caller), Some(blocked));
    }
    // (an event the game cannot tell of stands against it too)
    assert!(matches!(manager::check_safety(&mut caller), Err(Failure::Unavailable(_))));
}

#[test]
fn a_request_the_game_does_not_take_is_refused() {
    let _alone = lock(&SERIAL);
    let manager = manager();
    let mut caller = call::OwnThread;
    assert!(manager::ask(&mut caller, manager, false, None).is_err(), "no such function");
    locations::set(Location::saves_request, 0x8700_0440);
    fake::add_function(0x8700_0440, |_| CallResult::default());
    assert!(manager::ask(&mut caller, manager, false, None).is_err(), "nothing asked of the job");
    assert!(!choosing(JOB));
    fake::add_function(0x8700_0440, |_| {
        requested();
        fake::write(JOB + 5, &[1]);
        CallResult::default()
    });
    assert_eq!(manager::ask(&mut caller, manager, false, None), Ok(()));
    assert!(choosing(JOB));
    request::close();
}

#[test]
fn only_a_save_begun_after_the_request_counts() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 3);
    // (one begun before the request, committed after it)
    look(&mut s, 1, saves(3, 3, 1));
    assert_eq!((s.run, s.state()), (1, 1));
    look(&mut s, 2, saves(4, 4, 2));
    assert_eq!((s.run, s.state()), (1, 2));
}

#[test]
fn the_deadline_is_the_commit_s_not_the_look_s() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 0);
    look(&mut s, CONFIRM_TIMEOUT_NS + 5, saves(1, 1, CONFIRM_TIMEOUT_NS + 1));
    assert_eq!(s.state(), 3, "committed too late");
    s.ask(Intent::Save);
    told(&mut s, 1);
    look(&mut s, CONFIRM_TIMEOUT_NS + 5, saves(2, 2, CONFIRM_TIMEOUT_NS - 1));
    assert_eq!(s.state(), 2, "in time, seen late");
}

#[test]
fn a_request_during_a_save_is_made_after_it() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 0);
    s.ask(Intent::Save);
    look(&mut s, 1, saves(1, 1, 1));
    assert_eq!((s.run, s.state()), (2, 1), "the first save does not answer the second request");
    told(&mut s, 1);
    look(&mut s, 2, saves(1, 1, 1));
    assert_eq!(s.state(), 1);
    look(&mut s, 3, saves(2, 2, 3));
    assert_eq!((s.run, s.state()), (2, 2));
}

#[test]
fn a_retry_can_save_after_a_discarded_write() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 0);
    // The host opened progress.sav but discarded the write. Its number never becomes done.
    look(&mut s, START_TIMEOUT_NS, saves(1, 0, 0));
    look(&mut s, CONFIRM_TIMEOUT_NS, saves(1, 0, 0));
    assert_eq!(s.at, At::Failed(Why::Unconfirmed));

    // Storage is writable again. No other save has committed in the meantime.
    let retry = 60_000_000_000;
    s.ask(Intent::Save);
    tell(&mut s, retry, saves(1, 0, 0));
    look(&mut s, retry + 1, saves(2, 0, 0));
    assert_eq!(s.state(), 1);
    look(&mut s, retry + 2, saves(2, 2, retry + 2));
    assert_eq!((s.run, s.at), (2, At::Saved));
}

#[test]
fn only_the_pause_menu_blocks_a_save_by_pause_type() {
    for kind in PauseType::ALL {
        let menu = matches!(kind, PauseType::PreGame | PauseType::Game | PauseType::PostGame);
        assert_eq!(pause_menu_up(Some(kind.bit()), || unreachable!()), menu, "{kind:?}");
    }
    assert!(!pause_menu_up(Some(0), || true));
    assert!(pause_menu_up(None, || true));
    assert!(!pause_menu_up(None, || false));
}

#[test]
fn the_title_screen_is_known_before_game_data_exists() {
    use host_sys::fake;

    let _alone = crate::menus::PAUSE_TESTS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    fake::reset();
    crate::locations::fake::reset();
    fake::set_now(1);
    crate::menus::forget_screens();
    crate::menus::note_screen(crate::layout::menus::TITLE_SCREEN_VTABLE);
    assert!(crate::flags::GameData::current().is_none());
    assert_eq!(Game::now(None).refusal(), Some(Why::Title));
    crate::menus::forget_screens();
}

#[test]
fn without_the_pause_manager_only_the_pause_screen_counts() {
    use crate::layout::menus::{KEY_ITEMS_VTABLE, PANEL_FRAME_VTABLE, PAUSE_SCREEN_VTABLE, THREADS_VTABLE};
    use host_sys::fake;

    let _alone = crate::menus::PAUSE_TESTS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    fake::reset();
    crate::locations::fake::reset();
    fake::set_now(1);
    crate::menus::forget_screens();
    assert!(crate::pause::types().is_none());
    for screen in [PANEL_FRAME_VTABLE, KEY_ITEMS_VTABLE, THREADS_VTABLE, PAUSE_SCREEN_VTABLE] {
        crate::menus::note_screen(screen);
        assert!(crate::menus::up_now());
        assert_eq!(Game::now(None).paused, screen == PAUSE_SCREEN_VTABLE, "screen {screen:#x}");
    }
    fake::advance(200_000_000);
    assert!(!Game::now(None).paused);
    crate::menus::forget_screens();
}

#[test]
fn the_scheduler_exception_requires_a_stable_game_pause_and_active_playthrough() {
    let paused = Game { paused: true, played: true, ..Game::default() };
    let game = PauseType::Game.bit();
    assert_eq!(paused.availability(Some(game)), Ok(Route::Paused));
    for held in [
        None,
        Some(0),
        Some(PauseType::PreGame.bit()),
        Some(PauseType::PostGame.bit()),
        Some(game | PauseType::Debug.bit()),
    ] {
        assert_eq!(paused.availability(held), Err(Why::Paused));
    }
    for blocked in [
        Game { played: false, ..paused },
        Game { title: true, ..paused },
        Game { loading: true, ..paused },
        Game { event: true, ..paused },
        Game { movie: true, ..paused },
        Game { paused: false, ..paused },
    ] {
        assert_ne!(blocked.availability(Some(game)), Ok(Route::Paused));
    }
}

#[test]
fn game_over_blocks_saving_during_play_and_pause_even_with_a_live_map() {
    let over = PauseType::GameOver.bit();
    for held in [over, over | PauseType::Game.bit()] {
        let paused = pause_menu_up(Some(held), || unreachable!());
        let game = Game { played: true, paused, ..Game::default() };
        assert_eq!(game.availability(Some(held)), Err(Why::Restricted));
    }
}

#[test]
fn a_refusal_says_why() {
    let play = Game { played: true, ..Game::default() };
    assert_eq!(play.refusal(), None);
    // (back on the title, the map flag kept)
    assert_eq!(Game { title: true, loading: true, ..play }.refusal(), Some(Why::Title));
    assert_eq!(Game { loading: true, ..play }.refusal(), Some(Why::Loading));
    assert_eq!(Game { event: true, ..play }.refusal(), Some(Why::Cutscene));
    assert_eq!(Game { movie: true, ..play }.refusal(), Some(Why::Cutscene));
    assert_eq!(Game { paused: true, ..play }.refusal(), Some(Why::Paused));
    assert_eq!(Game::default().refusal(), Some(Why::Other));
}

#[test]
fn a_late_commit_does_not_revive_a_busy_request() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 0);
    look(&mut s, START_TIMEOUT_NS - 1, saves(0, 0, 0));
    assert_eq!(s.state(), 1, "before the hold");
    look(&mut s, START_TIMEOUT_NS, saves(0, 0, 0));
    assert_eq!((s.state(), WHYS[usize::from(s.why())]), (3, "busy"), "no save begun by then");
    look(&mut s, START_TIMEOUT_NS + 1, saves(1, 1, START_TIMEOUT_NS + 1));
    assert_eq!(s.at, At::Failed(Why::StartTimedOut), "a late commit must not trigger Quit or Restart");
    s.ask(Intent::Save);
    tell(&mut s, START_TIMEOUT_NS + 2, saves(1, 1, START_TIMEOUT_NS + 1));
    look(&mut s, START_TIMEOUT_NS + 3, saves(2, 2, START_TIMEOUT_NS + 3));
    assert_eq!((s.run, s.at), (2, At::Saved));
}

#[test]
fn a_retry_during_the_hold_cannot_use_the_delayed_write() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 0);
    s.ask(Intent::Save);
    look(&mut s, START_TIMEOUT_NS, saves(0, 0, 0));
    assert_eq!((s.run, s.at), (2, At::Asked));
    tell(&mut s, START_TIMEOUT_NS + 1, saves(1, 0, 0));
    look(&mut s, START_TIMEOUT_NS + 2, saves(1, 1, START_TIMEOUT_NS + 2));
    assert_eq!((s.run, s.state()), (2, 1), "the delayed write cannot answer the retry");
    look(&mut s, START_TIMEOUT_NS + 3, saves(2, 2, START_TIMEOUT_NS + 3));
    assert_eq!(s.at, At::Saved);
}

#[test]
fn a_write_seen_after_a_frame_stall_still_counts() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 0);
    look(&mut s, START_TIMEOUT_NS - 1, saves(0, 0, 0));
    look(&mut s, START_TIMEOUT_NS + 2, saves(1, 1, START_TIMEOUT_NS + 1));
    assert_eq!(s.at, At::Saved);
}

#[test]
fn a_save_in_progress_has_until_the_commit_deadline() {
    let mut s = SaveRequest::default();
    s.ask(Intent::Save);
    told(&mut s, 0);
    look(&mut s, START_TIMEOUT_NS, saves(1, 0, 0));
    assert_eq!(s.state(), 1);
    look(&mut s, CONFIRM_TIMEOUT_NS - 1, saves(1, 1, CONFIRM_TIMEOUT_NS - 1));
    assert_eq!(s.state(), 2);
}

#[test]
fn a_publication_after_the_deadline_cannot_confirm_the_original_request() {
    for intent in [Intent::Save, Intent::SaveThenExit] {
        let mut s = SaveRequest::default();
        s.ask(intent);
        told(&mut s, 0);
        look(&mut s, CONFIRM_TIMEOUT_NS, saves(1, 0, 0));
        assert_eq!(s.at, At::Failed(Why::Unconfirmed));
        look(&mut s, CONFIRM_TIMEOUT_NS + 1, saves(1, 1, CONFIRM_TIMEOUT_NS + 1));
        assert_eq!(s.at, At::Failed(Why::Unconfirmed));
    }
}

#[test]
fn a_stale_cancel_cannot_disarm_a_new_exit_or_extend_its_deadline() {
    let mut s = SaveRequest::default();
    s.ask(Intent::SaveThenExit);
    let old = s.run;
    s.cancel(old);
    let start = 1_000_000_000;
    let deadline = start + CONFIRM_TIMEOUT_NS;
    s.ask(Intent::SaveThenExit);
    tell(&mut s, start, saves(0, 0, 0));
    s.cancel(old);
    look(&mut s, deadline, saves(1, 1, deadline));
    assert_eq!(s.at, At::Saved);

    s.ask(Intent::SaveThenExit);
    tell(&mut s, deadline, saves(1, 1, deadline));
    let next = deadline + CONFIRM_TIMEOUT_NS;
    s.cancel(old);
    look(&mut s, next + 1, saves(2, 2, next));
    assert_eq!(s.at, At::Failed(Why::PublishedUnconfirmed));
}

#[test]
fn the_start_deadline_runs_from_submission_even_after_a_retry() {
    let mut s = SaveRequest::default();
    s.ask(Intent::SaveThenExit);
    told(&mut s, 0);
    look(&mut s, START_TIMEOUT_NS, saves(0, 0, 0));
    assert_eq!(s.at, At::Failed(Why::StartTimedOut));
    let retry = CONFIRM_TIMEOUT_NS + 1;
    s.ask(Intent::SaveThenExit);
    tell(&mut s, retry, saves(1, 1, retry));
    look(&mut s, retry + START_TIMEOUT_NS - 1, saves(1, 1, retry));
    assert!(s.awaiting_result());
    look(&mut s, retry + START_TIMEOUT_NS, saves(1, 1, retry));
    assert_eq!(s.at, At::Failed(Why::StartTimedOut));
}

#[test]
fn cancellation_keeps_a_late_write_from_answering_a_power_action() {
    let mut s = SaveRequest::default();
    s.ask(Intent::SaveThenExit);
    s.cancel(s.run);
    assert_eq!(s.at, At::Failed(Why::Other));
    s.ask(Intent::SaveThenExit);
    told(&mut s, 0);
    s.cancel(s.run);
    look(&mut s, 1, saves(1, 1, 1));
    assert_eq!(s.at, At::Failed(Why::Other));
    s.ask(Intent::Save);
    told(&mut s, 1);
    look(&mut s, 2, saves(2, 2, 2));
    assert_eq!(s.at, At::Saved);
}
