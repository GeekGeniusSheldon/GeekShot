//! The Rust the game links, as one staticlib (`liblongshot_rs.a`): it re-exports the game's crates so their
//! `extern "C"` functions are in the library. Nothing is defined here; each crate it names is linked in whole.
//!
//! The rules for what it links:
//! - one staticlib for the whole program (this one): two would each carry their own `std`;
//! - built with the workspace's `game` profile (`panic = "abort"`): a panic stops the game, it never unwinds into C;
//! - no `extern "C"` function lets a panic out (with abort, none can).

/// The global allocator of all the game's Rust (host-sys's `alloc`): the system's, with an allocation refused at
/// Windows' commit limit tried again for up to 5 s, then the host's out-of-memory notice and stop, as the host's C and
/// the renderer's C++ do. Without it std aborts at once (exit 0xC0000409), with no notice and no crash window.
#[global_allocator]
static ALLOCATOR: host_sys::alloc::Waiting = host_sys::alloc::Waiting;

/// The game's code (game/crates/game-core): its engine callbacks and the inline sites' functions.
pub use game_core;
/// The audio renderer's mixing loops (game/crates/hos-audio-dsp): its `hos_audio_dsp_*` C ABI, which
/// host/nn_audio.c calls (`HOS_NATIVE_AUDIO_DSP`).
pub use hos_audio_dsp;
/// The nn::os synchronization objects (game/crates/hos-sync): its `hos_sync_*` functions, which host/nn_os_sync.c calls.
pub use hos_sync;
/// The game side: `game/game.h`'s functions (game/crates/longshot-game), over every game crate.
pub use longshot_game;
/// RenHDrum (third_party/renhdrum): its `renhdrum_*` C ABI, which host/rumble_renhdrum.c calls.
pub use renhdrum;
/// The widescreen picture's size (game/crates/wide-size): its `hos_output_*` and `hos_wide_*` C ABI, which
/// host/nn_applet.c, host/hos_main.c and host/rx_backend.c call (host/hos_wide_size.h).
pub use wide_size;
