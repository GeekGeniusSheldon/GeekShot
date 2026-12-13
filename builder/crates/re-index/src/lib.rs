//! The code index of the player's own game, for reverse engineering (docs/modding/tools.md, "re";
//! docs/dev/reference/reverse-engineering.md):
//!
//! - [`facts`]: what the lift's discovery knows of each function, as tab-separated files, and a range's instructions
//!   decoded (`longshot-builder dev facts` and `dev disasm` print them);
//! - [`index`]: an index made of them in a folder of its own ([`index::make`]: the facts and `index.json`, what they
//!   are of), and the queries over it ([`index::Index`]: callers, callees, xrefs, strings, constants, vtables, a
//!   function and its instructions), for `Longshot.exe mod re`.
//!
//! Everything here is made from the game's image: an index and every answer stay on the PC that made them (the
//! builder's cache, a developer's `~/.cache/longshot-dev/re`), never in a mod, a commit or a chat.

pub mod facts;
pub mod index;

#[cfg(any(test, feature = "testkit"))]
pub mod testkit;
