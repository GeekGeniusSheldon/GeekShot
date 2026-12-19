//! The settings' first open asks the host which controller the player plays with (the Auto layout's buttons), and the
//! host's answer may read a setting as the run started (since #4182, while no pad has been read, as at the open at
//! boot, `hos_pad_device` reads the start's Headset row: host/headset_pad.c `hos_headset_gamepad`). That read comes
//! from inside the open, which makes the start's settings: it gets none (the row's default) and the open finishes.
//! Before, it waited on the open it was part of, and the game stopped at its start with no window.
//!
//! Its own test binary: the open is once a process.

#![allow(clippy::unwrap_used, clippy::expect_used, reason = "a test")]

use std::sync::atomic::{AtomicU8, Ordering};
use std::time::Duration;

use longshot_game::settings_now;

/// What the host's first read below got: 0 not asked yet, 1 none (NULL), 2 the start's settings.
static FIRST_READ: AtomicU8 = AtomicU8::new(0);

/// The host's `hos_pad_device` with no pad read yet: the start's settings read for the Headset row
/// (`HOS_SETTING_START(headset, 0)`); no headset's controllers here, so the keyboard's layout (`HOS_PROMPT_KEYBOARD`).
fn pad_device_by_the_start() -> i32 {
    let got = if settings_now::game_settings_at_start().is_null() { 1 } else { 2 };
    let _ = FIRST_READ.compare_exchange(0, got, Ordering::Relaxed, Ordering::Relaxed);
    5
}

#[test]
fn the_first_open_finishes_when_the_host_reads_the_start_for_the_controller() {
    let (done, finished) = std::sync::mpsc::channel();
    // (the open on a thread of its own: one that waits on itself is left behind, and the test says so)
    std::thread::spawn(move || {
        host_sys::fake::set_pad_device_read(pad_device_by_the_start);
        let _ = settings_now::open();
        done.send(FIRST_READ.load(Ordering::Relaxed)).unwrap();
    });
    let read = finished
        .recv_timeout(Duration::from_secs(30))
        .expect("the settings' first open never finished: the host's read of the start waited on the open itself");
    assert_ne!(read, 0, "the open asked the host for the controller (the Auto layout)");
    assert_eq!(read, 1, "inside the open there is no start yet: the first read gets the row's default");
    assert!(!settings_now::game_settings_at_start().is_null(), "after the open, the start's settings are there");
}
