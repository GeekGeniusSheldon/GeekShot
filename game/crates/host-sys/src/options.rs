/// The game side's value of an option the menu shows but the game side knows (`rx_option_set`: the Debug tab's
/// inventory counts and Link's age).
pub fn set_renderer(id: i32, value: i32) {
    #[cfg(not(feature = "fake"))]
    // SAFETY: a call into the renderer's option table; it takes its own lock.
    unsafe {
        crate::ffi::rx_option_set(id, value);
    }
    #[cfg(feature = "fake")]
    crate::fake::set_renderer_option(id, value);
}

/// Asks for the options file to be written again: a setting kept in it changed without the menu. The menu's
/// writer runs on the calling thread (under the menu's lock), the game side's lines with it.
pub fn changed() {
    #[cfg(not(feature = "fake"))]
    // SAFETY: a call into the renderer's option table; it takes its own lock.
    unsafe {
        crate::ffi::hos_options_save();
    }
    #[cfg(feature = "fake")]
    crate::fake::options_changed();
}
