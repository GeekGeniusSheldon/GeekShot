//! What every stage of the builder (`longshot-builder`) shares.
//!
//! The builder turns a player's own dump into a game folder in stages (`docs/dev/reference/build.md`): read the game
//! files, lift the game's code, compile, finish. Each stage is a crate of its own; this one holds what they have in
//! common, so that they say the same things the same way:
//!
//! - [`report`]: the build's events, as JSON Lines for a launcher (`--output json`) or text for a person, from any thread;
//! - [`jobs`] and [`memory`]: how many workers a step may run, and the gate that starts a big one only when the memory
//!   free holds it;
//! - [`child`]: the programs a build starts, tied to it so none outlives it;
//! - [`curl`]: the system's curl, its options and where it is found.
//!
//! What the game's Rust takes too (errors, safe file writes, cache keys, locks) is build_base's, so a change here
//! rebuilds none of the game.

pub mod addons;
pub mod channel;
pub mod child;
pub mod control;
pub mod crash_block;
pub mod curl;
pub mod cursor_clip;
pub mod deck_haptics;
pub mod driver_caches;
pub mod env_line;
pub mod env_own;
#[cfg(target_os = "linux")]
pub mod files_linux;
pub mod files_rules;
#[cfg(windows)]
pub mod files_windows;
pub mod game_env;
pub mod game_layout;
pub mod game_log;
pub mod gamecube;
pub mod hid_imu;
pub mod jobs;
pub mod memory;
pub mod message_box;
pub mod pads;
pub mod portable;
#[cfg(target_os = "linux")]
pub mod private_folders;
pub mod report;
pub mod res;
#[cfg(target_os = "linux")]
pub mod sandbox_linux;
pub mod sandbox_windows;
#[cfg(target_os = "linux")]
pub mod session_bus;
pub mod settings_folder;
pub mod switch2;
pub mod user_folder;
pub mod vulkan;
#[cfg(windows)]
pub mod winusb;

mod sys;

// (the error every function here returns: build_base's)
pub use build_base::{Error, IoContext, NoCode, Result, disk_full, is_disk_full};

/// An on/off switch's value, as the game reads one (`gpu/vk/compat/longshot_env.h`): `1`, `on`, `yes`, `true` on;
/// empty, `0`, `off`, `no`, `false` off (any case, spaces around); `None` for any other word. The one parser of the
/// builder's switches: what an unknown word means is each switch's own default.
pub fn switch(value: &str) -> Option<bool> {
    match value.trim().to_ascii_lowercase().as_str() {
        "1" | "on" | "yes" | "true" => Some(true),
        "" | "0" | "off" | "no" | "false" => Some(false),
        _ => None,
    }
}
pub use sys::{
    allow_game_foreground, hidden_console, join_job, lower_priority, machine_registry, message_box,
    raise_window_of_child, run_game, run_game_with, running_programs, stay_awake, user_registry,
};
