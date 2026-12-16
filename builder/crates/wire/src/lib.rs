//! What the builder (build_core) and the game (longshot-game's builder_link) both write on the game's connections to
//! its builder, one codec for both ends (docs/dev/reference/build.md, "The game's channel to its builder"): the
//! frames ([`frame`]), the pads' requests ([`pads`]) and the file service's requests ([`files`]). Plain std and
//! nothing else, as the game links it.

pub mod files;
pub mod frame;
pub mod pads;
