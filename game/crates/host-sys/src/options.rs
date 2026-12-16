/// The game side's value of an option the menu shows but the game side knows (`rx_option_set`: the Debug tab's
/// inventory counts and Link's age).
pub fn set_renderer(id: i32, value: i32) {
    // SAFETY: a call into the renderer's option table; it takes its own lock.
    unsafe {
        crate::host::rx_option_set(id, value);
    }
}
