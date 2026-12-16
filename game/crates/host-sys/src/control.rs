/// Whether the control bridge runs (with it off, what feeds it does nothing).
#[must_use]
pub fn on() -> bool {
    // SAFETY: the host's int flag, read atomically.
    unsafe { crate::host::hos_control_on.load(core::sync::atomic::Ordering::Relaxed) != 0 }
}
