/// A control bridge client the builder listens for and handed over (Linux an fd, Windows a handle value), given to
/// the bridge (host/control.c), which owns it from then: `false` when it was not taken (the caller closes it).
#[must_use]
pub fn control_adopt(h: isize) -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call; the host takes the descriptor or handle.
        unsafe { crate::ffi::hos_control_adopt(h) == 1 }
    }
    #[cfg(feature = "fake")]
    {
        // (the tests' bridge: the client kept for [`fake_adopted`])
        let mut q = FAKE_ADOPTED.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        q.push(h);
        true
    }
}

/// The clients [`control_adopt`] took (the fake host's), taken now: the tests' control bridge.
#[cfg(feature = "fake")]
#[must_use]
pub fn fake_adopted() -> Vec<isize> {
    std::mem::take(&mut *FAKE_ADOPTED.lock().unwrap_or_else(std::sync::PoisonError::into_inner))
}
#[cfg(feature = "fake")]
static FAKE_ADOPTED: std::sync::Mutex<Vec<isize>> = std::sync::Mutex::new(Vec::new());

/// Whether the game holds a channel to the builder that started it: a restart can then build the game.
#[must_use]
pub fn has_channel() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call; reads the host's flag.
        unsafe { crate::ffi::bc_has_channel() == 1 }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::builder_channel_on()
    }
}

/// The channel's ends, handed over once to their one owner (`longshot-game`'s `builder_link`, which says hello and
/// holds the channel for the run): the read end and the write end, Linux the one SOCK_SEQPACKET socket's descriptor
/// in both (one to close), Windows two pipes' handle values, the caller's to close. `None` when the game has no
/// channel, or they were taken. After it,
/// [`has_channel`] is `false` and [`restart_to_apply`] has no channel: the owner asks.
#[must_use]
pub fn take_ends() -> Option<(i64, i64)> {
    #[cfg(not(feature = "fake"))]
    {
        let (mut rd, mut wr) = (-1i64, -1i64);
        // SAFETY: two valid out-pointers; the host writes both only when it returns 1.
        (unsafe { crate::ffi::bc_take(&raw mut rd, &raw mut wr) } == 1).then_some((rd, wr))
    }
    #[cfg(feature = "fake")]
    {
        None
    }
}

/// Asks the builder to build the game again and start it (`restart_to_apply`), the game to exit normally after:
/// `true` when the builder said yes. `false` with no channel (the game was not started by a builder, or another
/// call took it) or when the builder did not answer yes. Blocks until the answer; once a run.
#[must_use]
pub fn restart_to_apply() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call; the host opens, uses and closes the channel it claimed at the start.
        unsafe { crate::ffi::bc_restart_to_apply() == 1 }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::builder_request("restart_to_apply")
    }
}

/// Whether the sandbox holds this run at all (its files confined, or its seccomp filter on, which refuses `execve`):
/// the game then starts no process, and a restart is the builder's. Any thread.
#[must_use]
pub fn sandboxed() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: value calls.
        unsafe { crate::ffi::hos_sandbox_confined() != 0 || crate::ffi::hos_sandbox_network_closed() != 0 }
    }
    #[cfg(feature = "fake")]
    {
        false
    }
}

/// Whether the sandbox confines this run (`hos_sandbox_confined`, host/sandbox.h): its pads are then the builder's.
/// Any thread.
#[must_use]
pub fn confined() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_sandbox_confined() != 0 }
    }
    #[cfg(feature = "fake")]
    {
        false
    }
}
