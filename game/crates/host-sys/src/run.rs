/// An environment switch set for the rest of the run: the host's main thread at the start, before any other
/// thread. `false` refused.
#[must_use]
pub fn switch_set(name: &str, value: &str) -> bool {
    let (n, v) = (crate::c_string(name), crate::c_string(value));
    // SAFETY: two NUL-terminated strings the host copies.
    unsafe { crate::host::hos_switch_set(n.as_ptr(), v.as_ptr()) != 0 }
}

/// The game quits with `code` (`hos_quit`): the close (the mods' stores written) and the exit, on a thread of the
/// host's; this returns at once and the game runs on until the exit. Once: a later call does nothing. Under the
/// stand-in host, the code is kept ([`crate::fake::quit_code`]).
pub fn quit(code: i32) {
    // SAFETY: a plain call; the host keeps the code and starts its own thread.
    unsafe { crate::host::hos_quit(code) }
}

/// The calling thread runs below the game's priority.
pub fn thread_background() {
    // SAFETY: a plain call on the calling thread.
    unsafe { crate::host::hos_thread_background() }
}
