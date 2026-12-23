//! The hook-site runtime: what runs where the lifted game calls out to the game side.
//!
//! The builder places a hook at each site of the game's site tables (`game/sites/sites.toml` and the built-in mods'
//! `game/mods/<name>/sites.toml`, each site with its place in each supported game build). The hook reads a flag and,
//! when it is set, calls the site's slot with the guest thread's registers:
//!
//! ```c
//! if (hos_site_on_camera_lens) hos_site_fn_camera_lens(c);
//! ```
//!
//! This crate defines those flags and slots (from the site tables, `game/sites/sites.toml` and the built-in mods', by `build.rs`), and everything behind them:
//!
//! - [`chain`]: a site's chain of handlers, its owner and its subscribers, published whole and run by the hook;
//! - [`rules`]: data rules' values and tables, which the lifted code reads in C without calling back;
//! - [`program`]: a mod's rules (`rules.toml`) checked against a site, and one native interpreter a site that runs
//!   every mod's rules there as a link of its chain;
//! - [`retire`]: what was replaced while a hook may still read it, let go once no hook can;
//! - [`snapshot`]: each mod's published snapshot, the values its rules and handlers read at a hit;
//! - [`capture`]: what hits send back to the mod's script, per site and per thread, bounded;
//! - [`scratch`]: the few values a mod's handler keeps between hits on one thread;
//! - [`stats`]: each site's hits and time, counted in each thread's own [`lane`], read once a frame;
//! - [`cost`]: the frame's cost for a measurement (`HOS_FRAME_COST=1`): the acquire phase's steps and every site's hits,
//!   logged every 10 s;
//! - [`modsite`]: the pool of slots for the mods' own sites;
//! - [`vslot`]: the `vslot` sites, a host thunk put in a vtable's slot at the start;
//! - [`phase`]: the frame phases, and the [`MainThread`] token only the acquire phase makes (and `phase::in_place`, for
//!   a mod's serial site reached on that thread between two phases);
//! - `ffi`: `game_phase_run`, which the host's frame calls.
//!
//! A dormant site costs the hook one byte load and a predicted branch, as before. docs/dev/reference/hooks.md has
//! the whole; game/DESIGN.md, "Site chains", the rules.
#![allow(unsafe_code)]

pub mod capture;
pub mod chain;
pub mod cost;
mod ffi;
pub mod lane;
pub mod modsite;
pub mod phase;
pub mod program;
pub mod retire;
pub mod rules;
pub mod scratch;
mod slot;
pub mod snapshot;
pub mod stats;
mod table;
pub mod vslot;

pub use chain::{Handler, HandlerHandle, Retired, SharedSiteFn, SiteCx, SiteFn, SubFlags, SubHandle};
pub use phase::{MainCell, MainThread, Phase, PhaseFn, PhaseHandle};
pub use rules::{TableId, ValueId};
pub use table::{CSiteFn, Form, SITE_COUNT, SiteForm};

/// A site the host knows, by its index in the site table (the core's rows, then each built-in mod's).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct SiteId(pub(crate) usize);

/// Whether this game build's site tables place the site `name` (its `builds` entry for the build: the lift put its
/// hook in). A site a build does not place never runs, whatever functions the build has; a feature that needs one
/// is absent there.
#[must_use]
pub fn placed(name: &str) -> bool {
    placed_here().is_some_and(|names| names.binary_search(&name).is_ok())
}

/// Whether this game build's site tables place the site `name`, `None` when they do not name the build at all (no site
/// of the core's has an entry for it: the build is not supported, and nothing is placed).
#[must_use]
pub fn placed_in_build(name: &str) -> Option<bool> {
    placed_here().map(|names| names.binary_search(&name).is_ok())
}

/// What a named location is in a build ([`named_in`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum NamedKind {
    /// A function of the game's (a `fn` entry).
    Function,
    /// A datum of the game's: a global's slot, a vtable, a string (a `data` entry).
    Data,
    /// A field's offset in one of the game's structs (a `field` entry, 1 to [`FIELD_MAX`]): no address of the game's.
    Field(u32),
}

/// The largest offset a `field` entry may give, as the builder checks it (`builder/crates/sites/src/named.rs`).
pub const FIELD_MAX: u64 = 0xf_ffff;

/// What the site tables say the named location `name` is in the build `build_id` (its `[[location]]` entry for the
/// build, which the lift checks the game has); `None` where they give it none, or name no such build.
#[must_use]
pub fn named_in(build_id: &str, name: &str) -> Option<NamedKind> {
    let named = of_build(table::NAMED, build_id)?;
    named.binary_search_by_key(&name, |(n, _)| n).ok().map(|i| named[i].1)
}

/// A per-build table's entries for the build `build_id` (its row by the id's first digits); `None` for one it does not
/// name.
fn of_build<T>(table: &'static [(&str, &'static [T])], build_id: &str) -> Option<&'static [T]> {
    let build = build_id.to_ascii_lowercase();
    table.iter().find(|(b, _)| !b.is_empty() && build.starts_with(b)).map(|(_, entries)| *entries)
}

/// This build's placed sites, sorted; `None` for a build with no site table. Looked up once a run (every API call
/// asks it through `has()`); the stand-in host's build can change between tests, so there it is looked up each time.
fn placed_here() -> Option<&'static [&'static str]> {
    let find = || of_build(table::PLACED, &host_sys::info::build_id());
    #[cfg(not(feature = "fake"))]
    {
        static HERE: std::sync::OnceLock<Option<&'static [&'static str]>> = std::sync::OnceLock::new();
        *HERE.get_or_init(find)
    }
    #[cfg(feature = "fake")]
    {
        find()
    }
}

impl SiteId {
    /// The site of that name (`"camera.lens"`), `None` when the host has none (another game build's).
    #[must_use]
    pub fn by_name(name: &str) -> Option<Self> {
        table::SITES.iter().position(|s| s.name == name).map(SiteId)
    }

    /// Its name.
    #[must_use]
    pub fn name(self) -> &'static str {
        table::SITES[self.0].name
    }

    /// Its index in the site table.
    #[must_use]
    pub fn index(self) -> usize {
        self.0
    }

    /// What the site table says of it, `None` for a site no table of this checkout has.
    #[must_use]
    pub fn form(self) -> Option<SiteForm> {
        table::SITES[self.0].form
    }

    /// Whether it changes the game's outcome on a worker thread: only its engine callback, installed at start, runs
    /// there.
    #[must_use]
    pub fn is_outcome(self) -> bool {
        table::SITES[self.0].outcome
    }

    /// Who defines it: `"core"` (`game/sites/sites.toml`), a built-in mod's id (`"system/text"`: its
    /// `game/mods/<name>/sites.toml`), or `""` for a site no table of this checkout has.
    #[must_use]
    pub fn owner(self) -> &'static str {
        table::SITES[self.0].owner
    }

    /// Every site, in the site table's order.
    pub fn all() -> impl Iterator<Item = SiteId> {
        (0..SITE_COUNT).map(SiteId)
    }
}

/// Why a site refused what was asked.
#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum SiteError {
    /// The host has no site of that name.
    #[error("there is no hook site {0:?}")]
    Unknown(&'static str),
    /// The site changes the game's outcome on a worker thread: nothing is set there at run time.
    #[error("the hook site {0} changes the game's outcome on a worker thread: only its engine callback runs there")]
    Outcome(&'static str),
    /// The site has as many handlers, or subscribers, as it takes.
    #[error("the hook site {0} takes no more handlers")]
    Full(&'static str),
}

impl SiteError {
    /// A stable number for the error.
    #[must_use]
    pub fn code(&self) -> u32 {
        match self {
            SiteError::Unknown(_) => 1,
            SiteError::Outcome(_) => 2,
            SiteError::Full(_) => 3,
        }
    }
}

/// A test's turn, held to its end: the tests that run the phase or retire share one phase and one list of what is
/// retired. Another's reclaim, half done, has what a test waits for; another's run moves the phase to its thread.
#[cfg(test)]
pub(crate) fn turn() -> std::sync::MutexGuard<'static, ()> {
    static TURN: std::sync::Mutex<()> = std::sync::Mutex::new(());
    TURN.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
}
