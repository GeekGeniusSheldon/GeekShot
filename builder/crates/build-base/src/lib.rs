//! What the builder's crates and the game's Rust both take from the builder, and nothing that starts a program,
//! confines one or talks to it (build-core has those): a change there rebuilds no crate of the game.
//!
//! - [`Error`]: what stops a build: the sentence a player reads with a stable code, or a plain error with its cause;
//! - [`fsx`]: the file operations a build needs to be safe against a stopped run, a full disk or an antivirus (atomic
//!   writes, copies, links);
//! - [`game_args`]: the game's command line, read one way by the builder and the game;
//! - [`key`]: the hashes the caches are keyed by;
//! - [`lock`]: one build at a time in a work folder.

pub mod fsx;
pub mod game_args;
pub mod key;
pub mod lock;

mod error;
mod sys;

pub use error::{Error, IoContext, NoCode, Result, disk_full, is_disk_full};
