//! The system mod `system/cheats`: the crate's cheats and Debug rows on the game, through the native-only API
//! (`api::services::native`).
//!
//! **Its manifest.** The rows of [`crate::settings::settings`] and the permissions `memory.read` and `memory.write`
//! (the VM reads and writes the game's memory by address), `input.read` (opcode 8's buttons: the raw pad is read while
//! a running mod holds it) and `storage` (the cheats' switches).
//!
//! **Behind the crate's traits:**
//!
//! - [`crate::Memory`]: `memory_read_now` and `memory_write_now`, made at once and in the VM's order, so a read sees
//!   the run's own writes; `memory_bases` for main's and the heap's bases and the end of main's code.
//! - [`crate::Buttons`]: `pad_hid`, the controller as `HidNpadButton` bits; 0 while the Insert menu is open.
//! - [`crate::CheatSource`]: `cheat_files`, the other mods' `cheats/*.txt`, when mods were on at the start
//!   (`mods_on_at_start`: Safe start runs none). Each file is read here, at most 4 MiB.
//! - [`crate::SwitchStore`]: the mod's global storage, a key a cheat (`"cheat_2b566ca1"`: `true` or `false`). An older
//!   list's `"cheats"` is not read.
//! - [`crate::BuildId`]: the `build_id`.
//!
//! **Its life.**
//!
//! - `start`: the cheat rows put back to their defaults (they hold for the run: [`crate::settings::PER_RUN`]), the
//!   rows applied to the game's Debug knobs (`game_core::debug`), the cheats found and loaded, their log lines, the Mods
//!   tab's list published ([`crate::tab`]).
//! - `frame` (the acquire phase, once each frame the game presents): the switches the
//!   Mods tab asked for, then the cheats that are on, from the 60th frame; while Enable cheats is on, every tenth
//!   frame the inventory's rows and Time of day's hour put at what the game says, locked while unavailable.
//! - `setting_changed`: the rows applied again.
//! - `stop`: through the journal, the Debug knobs back to the game as shipped, the cheat action closed and the Mods
//!   tab's list emptied.
//!
//! **Stopping undoes the cheats' writes**, as every mod's: `memory_write_now` journals each write that changed
//! something, one entry an address however often a cheat writes it again (its first "before" kept), and the stop puts
//! each back where the game still holds the cheat's value. (The C left them; the game's next write of that memory was
//! its own.)

use std::cell::RefCell;
use std::io::Read as _;
use std::ops::Range;
use std::path::PathBuf;

use api::journal::Live;
use api::mods::{Mod, ModCx, ModError};
use api::services::native::CheatFile;
use api::services::{ModApi, ModStorage};
use api::settings::{SettingKind, SettingValue};
use api::storage::Scope;
use game_core::travel::Inventory;

use crate::cheats::{BuildId, CheatSource, Cheats, MAX_FILE_BYTES, SwitchStore};
use crate::debug_tab::{AMOUNT_MOST, DebugData, InventoryRow, RUPEE_MOST, RUPEES};
use crate::error::CheatError;
use crate::memory::{Memory, Region, Unmapped};
use crate::settings::{
    self, DEBUG_TOOLS, FREE_CAMERA, FREEZE_DAY_PASSAGE, HEART_PROTECTION, INVINCIBLE, MOVEMENT_SPEED, NO_CLIP_FLIGHT,
};
use crate::{command, debug_tab, notice, tab};

/// The mod's id.
pub const ID: &str = "system/cheats";

/// Why the inventory's rows and Time of day are locked while there is no save to read or change.
const NO_SAVE: &str = "Load a save first.";
/// Why Rupees is locked when the save is loaded but its balance or wallet cap is unknown.
const RUPEES_UNAVAILABLE: &str = "Waiting for the game's rupee balance and wallet capacity.";
/// Frames between two looks at the inventory and the clock for the rows.
const FOLLOW_FRAMES: u32 = 10;
/// How long a row keeps the player's value once the game has no edit left to make (the game's counts are read twice a
/// second).
const SETTLE_NS: i64 = 1_500_000_000;
/// The counts' reads, after the last that saw a change's edits still queued, that the next change waits at most for
/// the change to show: about 3 s of Link's updates (the counts are read twice a second, and only while he updates). The
/// game makes a pouch's change, a song's flag and the rupees a few updates after it takes the edit; one still not shown
/// by then was turned down.
const EXPIRY: u64 = 6;

/// The developer area's Autosave setting (the Debug tab's), turned off as the cheats are turned on.
const AUTOSAVE_ROW: &str = "autosave:";
/// The mod that declares it.
const AUTOSAVE_MOD: &str = "system/developer";

// ---- the rows on the game's Debug knobs ----

/// What the rows say, read once.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Rows {
    /// Enable cheats.
    pub tools: bool,
    /// Heart protection's row.
    pub hearts: bool,
    /// Invincible's row.
    pub invincible: bool,
    /// No-clip flight's row.
    pub flight: bool,
    /// Free camera's row.
    pub camera: bool,
    /// Movement speed's choice.
    pub speed: i64,
    /// Freeze day passage's row.
    pub day_frozen: bool,
}

/// The Debug knobs the rows give: heart protection, invincibility, flight, the free camera, Link's speed and the day held.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Knobs {
    /// Link takes no damage.
    pub hearts: bool,
    /// Link takes no hit at all.
    pub invincible: bool,
    /// No-clip flight: its row (which the double-tap shortcut flips, host/nn_hid.c), while the tools are on.
    pub flight: bool,
    /// The free camera.
    pub camera: bool,
    /// Link's speed in percent.
    pub speed: u16,
    /// The time of day stands still.
    pub day_frozen: bool,
    /// The cheat action is taken.
    pub actions: bool,
}

impl Knobs {
    /// The game as shipped: what the mod's stop leaves.
    pub const OFF: Knobs = Knobs {
        hearts: false,
        invincible: false,
        flight: false,
        camera: false,
        speed: 100,
        day_frozen: false,
        actions: false,
    };

    /// The knobs of `rows`: each the row's, while the tools are on (a test run sets the rows it needs with
    /// `LONGSHOT_SET`, as `system/cheats:debug_tools=1,system/cheats:heart_protection=1`).
    #[must_use]
    pub fn of(rows: Rows) -> Self {
        Knobs {
            hearts: rows.tools && rows.hearts,
            invincible: rows.tools && rows.invincible,
            flight: rows.tools && rows.flight,
            camera: rows.tools && rows.camera,
            speed: if rows.tools { settings::speed_percent(rows.speed) } else { 100 },
            day_frozen: rows.tools && rows.day_frozen,
            actions: rows.tools,
        }
    }

    /// Sets them in the game.
    pub fn apply(self) {
        game_core::debug::set_tools_on(self.actions);
        game_core::debug::set_heart_protection(self.hearts);
        game_core::debug::set_invincible(self.invincible);
        game_core::debug::set_flight(self.flight);
        game_core::debug::set_free_camera(self.camera);
        game_core::debug::set_speed_percent(i32::from(self.speed));
        game_core::debug::set_day_frozen(self.day_frozen);
        command::set_open(self.actions);
    }
}

// ---- the API behind the crate's traits ----

/// The game's memory through the API: read and written at once.
struct ApiMemory<'r, 'a> {
    api: RefCell<&'r mut ModApi<'a>>,
    bases: Bases,
}

/// Main's base, the end of its code, the heap's base.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Bases {
    main: u64,
    code_end: u64,
    heap: u64,
}

impl Memory for ApiMemory<'_, '_> {
    fn read(&self, address: u64, buf: &mut [u8]) -> Result<(), Unmapped> {
        self.api.borrow_mut().memory_read_now(address, buf).map_err(|_| Unmapped)
    }

    fn write(&mut self, address: u64, bytes: &[u8]) -> Result<(), Unmapped> {
        self.api.get_mut().memory_write_now(address, bytes).map_err(|_| Unmapped)
    }

    fn region_base(&self, region: Region) -> u64 {
        match region {
            Region::Main => self.bases.main,
            Region::Heap => self.bases.heap,
        }
    }

    fn main_code(&self) -> Range<u64> {
        self.bases.main..self.bases.code_end
    }
}

/// The other mods' cheat files, as the API listed them.
struct Files {
    files: Vec<CheatFile>,
}

impl Files {
    fn path(&self, mod_folder: &str, file: &str) -> Option<&PathBuf> {
        self.files
            .iter()
            .find(|f| f.owner == mod_folder && f.path.file_name().is_some_and(|n| n.to_string_lossy() == file))
            .map(|f| &f.path)
    }
}

impl CheatSource for Files {
    fn mods(&self) -> Vec<String> {
        let mut out: Vec<String> = Vec::new();
        for f in &self.files {
            if !out.contains(&f.owner) {
                out.push(f.owner.clone());
            }
        }
        out
    }

    fn cheat_files(&self, mod_folder: &str) -> Option<Vec<String>> {
        let names: Vec<String> = self
            .files
            .iter()
            .filter(|f| f.owner == mod_folder)
            .filter_map(|f| f.path.file_name().map(|n| n.to_string_lossy().into_owned()))
            .collect();
        (!names.is_empty()).then_some(names)
    }

    fn read(&self, mod_folder: &str, file: &str) -> Result<Vec<u8>, CheatError> {
        let failed = |why: String| CheatError::Read { mod_folder: mod_folder.to_owned(), file: file.to_owned(), why };
        let path = self.path(mod_folder, file).ok_or_else(|| failed("it is no longer listed".into()))?;
        let f = std::fs::File::open(path).map_err(|e| failed(e.to_string()))?;
        let size = f.metadata().map_err(|e| failed(e.to_string()))?.len();
        if size > MAX_FILE_BYTES as u64 {
            return Err(CheatError::TooLarge {
                mod_folder: mod_folder.to_owned(),
                file: file.to_owned(),
                size: usize::try_from(size).unwrap_or(usize::MAX),
            });
        }
        let mut bytes = Vec::new();
        // (its buffer with no wait at the commit limit, from 64 KiB (host_sys::alloc::NO_WAIT_FROM; a smaller one
        // waits as anywhere): refused, the file's load error, the game goes on; the read after it waits as anywhere,
        // as host_sys::alloc::read_file's)
        host_sys::alloc::no_wait(|| bytes.try_reserve_exact(usize::try_from(size).unwrap_or(usize::MAX)))
            .map_err(|e| failed(e.to_string()))?;
        // (at most one byte more than a file may be: one that grew since is refused by the load)
        f.take(MAX_FILE_BYTES as u64 + 1).read_to_end(&mut bytes).map_err(|e| failed(e.to_string()))?;
        Ok(bytes)
    }
}

/// The cheats' switches in the mod's global storage.
struct StoredSwitches<'s> {
    storage: ModStorage<'s>,
}

impl SwitchStore for StoredSwitches<'_> {
    fn get(&self, key: &str) -> Option<bool> {
        let kept = self.storage.get(key).ok()??;
        match &*kept {
            "true" => Some(true),
            "false" => Some(false),
            _ => None,
        }
    }

    fn set(&mut self, key: &str, on: bool) {
        if let Err(e) = self.storage.set(key, if on { "true" } else { "false" }) {
            host_sys::log::warn(&format!("cheats: the switch {key} could not be kept: {e}"));
        }
    }
}

/// Whether the Insert menu is open now.
fn insert_menu_open() -> bool {
    host_sys::settings_link::menu_open()
}

// ---- the mod ----

/// A row that follows the game: the value it was last given (from the game, or by the player), and until when the
/// player's value stands while the game has not made it.
#[derive(Debug, Clone, Default)]
struct Follow {
    shown: Option<i64>,
    wait_until: Option<i64>,
    /// An inventory row's most ([`CheatsMod::most`]), read once.
    most: Option<i64>,
}

impl Follow {
    /// The value to give the row for the game's `game`, `None` to leave it: while the player's change waits for the game
    /// (`busy`: edits still queued), until the game has it or [`SETTLE_NS`] passed.
    fn next(&mut self, game: i64, busy: bool, now: i64) -> Option<i64> {
        if let Some(until) = self.wait_until {
            if busy {
                self.wait_until = Some(now.saturating_add(SETTLE_NS));
                return None;
            }
            if now < until && self.shown != Some(game) {
                return None;
            }
            self.wait_until = None;
        }
        if self.shown == Some(game) {
            return None;
        }
        self.shown = Some(game);
        Some(game)
    }

    /// The player set the row to `value`.
    fn set(&mut self, value: i64, now: i64) {
        self.shown = Some(value);
        self.wait_until = Some(now.saturating_add(SETTLE_NS));
    }
}

/// The player's inventory changes on their way to the game. An edit is worked out from what Link holds, and the game
/// may make less than was asked (a bag's most, a song's flag written later) or more (a Bow comes with a Quiver, a Bomb
/// Bag with bombs, a mask returns the others), and makes it some updates after it takes it: so a change waits while
/// the one before is not yet in the game's counts, and is worked out from the counts that show it, one row at a time,
/// in the order of the changes (#2980).
#[derive(Debug, Default)]
struct Changes {
    /// Rows changed and not edited yet: each one's newest value, in the order of the rows' last changes (a mask given
    /// returns the others: the one asked last must be given last).
    held: Vec<(usize, i64)>,
    /// The change whose edits are out, until the counts show it.
    out: Option<Out>,
}

/// A change sent to the game, not yet seen in its counts.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Out {
    /// The counts' read when its edits were last still queued (at first, the one it was worked out from).
    at: u64,
    /// Its row.
    row: usize,
    /// The row's value asked, as the counts show it once made ([`asked`]).
    want: i64,
    /// The row's value in the counts it was worked out from ([`counted`]).
    was: Option<i64>,
    /// The last read since none of its edits is queued, and the row's value in it.
    seen: Option<(u64, Option<i64>)>,
}

/// The most an amount row's value reads ([`InventoryRow::value`]): the rupees' [`RUPEE_MOST`], another amount's
/// [`AMOUNT_MOST`].
fn most(row: &InventoryRow) -> i64 {
    i64::from(if row.key == RUPEES { RUPEE_MOST } else { AMOUNT_MOST })
}

/// What `row` holds in `counts`, for an edit's check: [`InventoryRow::value`] with [`most`], but the rupees' balance as
/// it is. An overfull balance (more than the wallet holds) reads as the cap in the row, and a decrement to the cap that
/// is not yet made would read as made.
fn counted(row: &InventoryRow, data: &DebugData, counts: &[Option<i32>]) -> Option<i64> {
    row.value(data, counts, if row.key == RUPEES { i64::MAX } else { most(row) })
}

/// The value `row` shows once Link holds what `want` asks, as [`InventoryRow::value`] reads it with [`most`]: an
/// amount at most what its edits make, [`AMOUNT_MOST`], or for the rupees the wallet's cap read with the counts (at
/// most [`RUPEE_MOST`]).
fn asked(data: &DebugData, inventory: &Inventory, row: &InventoryRow, want: i64) -> i64 {
    match row.items.as_slice() {
        &[one] if data.items.get(one).is_some_and(|it| it.amount) => {
            let cap = inventory.rupee_cap.filter(|&cap| cap > 0 && row.key == RUPEES);
            want.clamp(0, cap.map_or(most(row), |cap| i64::from(cap).min(most(row))))
        }
        &[_] => i64::from(want > 0),
        tiers => want.clamp(0, i64::try_from(tiers.len()).unwrap_or(0)),
    }
}

impl Changes {
    /// Row `i` changed by the player to `want`.
    fn hold(&mut self, i: usize, want: i64) {
        self.held.retain(|&(row, _)| row != i);
        self.held.push((i, want));
    }

    /// Whether row `i` has a change not edited yet.
    fn holds(&self, i: usize) -> bool {
        self.held.iter().any(|&(row, _)| row == i)
    }

    /// Whether row `i` has a change not edited yet, or one whose edits are out: either stands until the game has it.
    fn stands(&self, i: usize) -> bool {
        self.holds(i) || self.out.is_some_and(|out| out.row == i)
    }

    /// The edits to make now for the oldest held change, none while the one before is out. That one is done once none
    /// of its edits is queued (`busy`), the counts were read twice more (the later read began after the last edit), and
    /// they show its row as asked, or changed and the same at two reads in a row (the game made less or more: a bag's
    /// most), or [`EXPIRY`] reads passed (the game turned it down). `inventory.read` counts the counts' reads.
    fn edits(&mut self, data: &DebugData, inventory: &Inventory, busy: bool) -> Vec<i32> {
        let (counts, read) = (&inventory.counts, inventory.read);
        if let Some(out) = self.out.as_mut() {
            if busy {
                out.at = read;
                out.seen = None;
                return Vec::new();
            }
            let row = data.rows.get(out.row);
            let now = row.and_then(|row| counted(row, data, counts));
            let still = out.seen.is_some_and(|(r, v)| r < read && v == now);
            if read > out.at && out.seen.is_none_or(|(r, _)| r < read) {
                out.seen = Some((read, now));
            }
            if read < out.at.saturating_add(2) {
                return Vec::new();
            }
            let shown = now == Some(out.want);
            let changed = still && now.is_some() && now != out.was;
            if !shown && !changed {
                if read < out.at.saturating_add(EXPIRY) {
                    return Vec::new();
                }
                host_sys::log::info(&format!(
                    "cheats: {} asked {} not in the game's counts after {EXPIRY} reads: the next change goes",
                    row.map_or("?", |r| r.key.as_str()),
                    out.want
                ));
            }
            self.out = None;
        }
        // (the oldest change's edits; a row the counts show as asked already has none, and the next is looked at)
        while !self.held.is_empty() {
            let (i, want) = self.held.remove(0);
            let Some(row) = data.rows.get(i) else { continue };
            let codes = row.actions(data, inventory, want);
            if !codes.is_empty() {
                let was = counted(row, data, counts);
                self.out = Some(Out { at: read, row: i, want: asked(data, inventory, row, want), was, seen: None });
                return codes;
            }
        }
        Vec::new()
    }
}

/// The Cheats mod.
pub struct CheatsMod {
    cheats: Option<(Cheats, Bases)>,
    /// The inventory's rows, in `debug.json`'s order.
    inventory: Vec<Follow>,
    /// The inventory's changes not yet in the game.
    changes: Changes,
    /// The hour of Time of day.
    clock: Follow,
    /// Whether the inventory, Rupees and Time of day are locked, `None` not set since the start.
    locked: Option<(bool, bool, bool)>,
    /// Frames since the last look at the game for the rows.
    frames: u32,
    /// The rows as last applied (at the start and each setting's change): read every frame without asking the
    /// settings five times.
    rows: Rows,
}

impl CheatsMod {
    pub(crate) fn new() -> Self {
        CheatsMod {
            cheats: None,
            inventory: vec![Follow::default(); debug_tab::data().rows.len()],
            changes: Changes::default(),
            clock: Follow::default(),
            locked: None,
            frames: 0,
            rows: Rows::default(),
        }
    }

    fn rows(&self, cx: &mut ModCx<'_>) -> Rows {
        let s = cx.settings();
        Rows {
            tools: s.get_bool(DEBUG_TOOLS).unwrap_or(false),
            hearts: s.get_bool(HEART_PROTECTION).unwrap_or(false),
            invincible: s.get_bool(INVINCIBLE).unwrap_or(false),
            flight: s.get_bool(NO_CLIP_FLIGHT).unwrap_or(false),
            camera: s.get_bool(FREE_CAMERA).unwrap_or(false),
            speed: match s.get(MOVEMENT_SPEED) {
                Ok(SettingValue::Int(i)) => i,
                _ => 0,
            },
            day_frozen: s.get_bool(FREEZE_DAY_PASSAGE).unwrap_or(false),
        }
    }

    fn apply(&mut self, cx: &mut ModCx<'_>) {
        let tools_were_on = self.rows.tools;
        self.rows = self.rows(cx);
        Knobs::of(self.rows).apply();
        // (a change held while the tools were on is not made when they come back)
        if !self.rows.tools {
            self.changes = Changes::default();
        } else if !tools_were_on {
            self.follow(cx, &game_core::travel::inventory());
        }
    }

    /// The cheat rows back to their defaults: they hold for the run.
    fn reset_rows(&mut self, cx: &mut ModCx<'_>) {
        let Some(manifest) = cx.manifest() else { return };
        for d in manifest.settings.iter().filter(|d| settings::per_run(&d.key)) {
            let mut s = cx.settings();
            if s.get(&d.key).is_ok_and(|v| v != d.default)
                && let Err(e) = s.set(&d.key, &d.default)
            {
                host_sys::log::warn(&format!("cheats: the row {} could not be put back: {e}", d.key));
            }
        }
    }

    /// The cheats of the mods that were on at the start.
    fn load(cx: &mut ModCx<'_>) -> Result<Option<(Cheats, Bases)>, ModError> {
        if !cx.api.mods_on_at_start() {
            return Ok(None);
        }
        let files = Files { files: cx.api.cheat_files()? };
        if files.files.is_empty() {
            return Ok(None);
        }
        let build = match BuildId::from_hex(&cx.api.build_id()) {
            Ok(b) => b,
            Err(e) => {
                host_sys::log::warn(&format!("cheats: {e}: no cheats are read"));
                return Ok(None);
            }
        };
        let bases = match cx.api.memory_bases() {
            Ok((main, code_end, heap)) => Bases { main, code_end, heap },
            Err(e) => {
                host_sys::log::warn(&format!("cheats: the game's memory cannot be reached ({e}): no cheats run"));
                return Ok(None);
            }
        };
        let switches = StoredSwitches { storage: cx.storage(Scope::Global)? };
        let (cheats, report) = Cheats::load(&files, &build, bases.code_end.saturating_sub(bases.main), &switches);
        for line in report.log_lines(&cheats).to_string().lines() {
            host_sys::log::info(line);
        }
        Ok(Some((cheats, bases)))
    }

    /// The switches the Mods tab asked for since the last frame.
    fn switch_asked(&mut self, cx: &mut ModCx<'_>) {
        let asked = tab::take_asked();
        let Some((cheats, _)) = self.cheats.as_mut() else { return };
        if asked.is_empty() {
            return;
        }
        let mut switches = match cx.storage(Scope::Global) {
            Ok(storage) => StoredSwitches { storage },
            Err(e) => {
                host_sys::log::warn(&format!("cheats: the switches cannot be kept ({e})"));
                return;
            }
        };
        for (i, on) in asked {
            let Some(key) = cheats.cheats().get(i).map(|c| c.key().as_str().to_owned()) else { continue };
            match cheats.set(&key, on, &mut switches) {
                Ok(c) => host_sys::log::info(&format!(
                    "cheats: {}/{} {}",
                    c.mod_folder(),
                    c.name(),
                    if on { "on" } else { "off" }
                )),
                Err(e) => host_sys::log::info(&format!("cheats: {e}")),
            }
        }
        tab::publish(cheats);
    }
}

impl CheatsMod {
    /// A row's value now as a number: a choice's index, a slider's value, a toggle's 0 or 1 (0 when it has none).
    fn value(cx: &mut ModCx<'_>, key: &str) -> i64 {
        match cx.settings().get(key) {
            Ok(SettingValue::Int(i)) => i,
            Ok(SettingValue::Bool(b)) => i64::from(b),
            _ => 0,
        }
    }

    /// One of the cheats' actions, taken at Link's next update (refused, and logged, while the tools are off).
    fn act(code: i32) {
        if let Err(e) = command::run(i64::from(code), command::Origin::Menu) {
            host_sys::log::warn(&format!("cheats: the action {code} is refused: {e}"));
        }
    }

    /// Whether a save is loaded now: the pouch was read (its first item's count) and the game is not on the title.
    fn save_loaded(counts: &[Option<i32>]) -> bool {
        counts.first().copied().flatten().is_some()
            && game_core::state::read().is_some_and(|s| s.mode != game_core::state::Mode::Title)
    }

    /// A row's most: its slider's top (1 for a toggle's, its last choice's for a tiered one).
    fn most(cx: &mut ModCx<'_>, key: &str) -> i64 {
        let Some(manifest) = cx.manifest() else { return 0 };
        match manifest.settings.iter().find(|d| d.key == key).map(|d| &d.kind) {
            Some(SettingKind::Slider { hi, .. }) => *hi,
            Some(SettingKind::Choice { choices, .. }) => i64::try_from(choices.len()).unwrap_or(1) - 1,
            _ => 1,
        }
    }

    /// The inventory's rows and Time of day's hour at what the game says, and locked while it says nothing.
    fn follow(&mut self, cx: &mut ModCx<'_>, inventory: &Inventory) {
        let loaded = Self::save_loaded(&inventory.counts);
        let data = debug_tab::data();
        let mut rupees_available = false;
        if let Some(i) = data.rows.iter().position(|r| r.key == debug_tab::RUPEES) {
            rupees_available =
                loaded && data.rows[i].value(data, &inventory.counts, i64::from(debug_tab::RUPEE_MOST)).is_some();
            if !rupees_available {
                self.inventory[i] = Follow::default();
                self.changes.held.retain(|&(row, _)| row != i);
            }
        }
        #[allow(clippy::cast_possible_truncation, reason = "the clock's hours, 0 up to 24")]
        let hour = game_core::state::read().and_then(|s| s.hours).map(|h| (h as i64).clamp(0, 23));
        self.lock(cx, !loaded, !rupees_available, hour.is_none());
        let now = host_sys::time::now_ns();
        if let Some(hour) = hour
            && let Some(v) = self.clock.next(hour, false, now)
        {
            Self::put(cx, debug_tab::CLOCK_HOUR, &SettingValue::Int(v));
        }
        if !loaded {
            game_core::debug::clear_queued_actions();
            // (nor is a change held for that save)
            self.changes = Changes::default();
            return;
        }
        self.send_changes(inventory);
        let busy = game_core::debug::queued_actions() > 0;
        for (i, (row, follow)) in data.rows.iter().zip(&mut self.inventory).enumerate() {
            // (a change held or out stands until the game has it)
            if self.changes.stands(i) {
                continue;
            }
            let most = *follow.most.get_or_insert_with(|| Self::most(cx, &row.key));
            let Some(game) = row.value(data, &inventory.counts, most) else { continue };
            let Some(v) = follow.next(game, busy, now) else { continue };
            let toggle = matches!(cx.settings().get(&row.key), Ok(SettingValue::Bool(_)));
            let value = if toggle { SettingValue::Bool(v != 0) } else { SettingValue::Int(v) };
            Self::put(cx, &row.key, &value);
        }
    }

    /// A row of the mod's own set to what the game says.
    fn put(cx: &mut ModCx<'_>, key: &str, value: &SettingValue) {
        if let Err(e) = cx.settings().set(key, value) {
            host_sys::log::warn(&format!("cheats: the row {key} could not follow the game: {e}"));
        }
    }

    /// The reasons the inventory, Rupees and Time of day are locked, when that changed.
    fn lock(&mut self, cx: &mut ModCx<'_>, inventory: bool, rupees: bool, clock: bool) {
        if self.locked == Some((inventory, rupees, clock)) {
            return;
        }
        self.locked = Some((inventory, rupees, clock));
        let rows = debug_tab::data().rows.iter().map(|r| {
            let why = inventory
                .then_some(NO_SAVE)
                .or_else(|| (rupees && r.key == debug_tab::RUPEES).then_some(RUPEES_UNAVAILABLE));
            (r.key.as_str(), why)
        });
        for (key, why) in rows.chain([(debug_tab::SET_TIME, clock.then_some(NO_SAVE))]) {
            if let Err(e) = cx.settings().set_locked(key, why) {
                host_sys::log::warn(&format!("cheats: the row {key} could not be locked: {e}"));
            }
        }
    }

    /// A change of inventory row `i`: the player's makes the game's edits; the row following the game does nothing.
    fn inventory_changed(&mut self, cx: &mut ModCx<'_>, i: usize) {
        let data = debug_tab::data();
        let (Some(row), Some(follow)) = (data.rows.get(i), self.inventory.get_mut(i)) else { return };
        let want = Self::value(cx, &row.key);
        // (the mod's own change, following the game; a row never followed starts at its default, 0)
        if follow.shown == Some(want) {
            return;
        }
        let inventory = game_core::travel::inventory();
        let loaded = Self::save_loaded(&inventory.counts);
        if row.key == debug_tab::RUPEES {
            if !loaded || row.value(data, &inventory.counts, i64::from(debug_tab::RUPEE_MOST)).is_none() {
                self.follow(cx, &inventory);
                return;
            }
            if self.locked.is_some_and(|(_, rupees, _)| rupees) {
                return;
            }
        }
        if !loaded {
            host_sys::log::info("cheats: load a save to edit the inventory");
            return;
        }
        follow.set(want, host_sys::time::now_ns());
        self.changes.hold(i, want);
        self.send_changes(&inventory);
    }

    /// The edits for the held changes queued, when the earlier ones are in the game's counts.
    fn send_changes(&mut self, inventory: &Inventory) {
        let busy = game_core::debug::queued_actions() > 0;
        let sent: Vec<usize> = self.changes.held.iter().map(|&(i, _)| i).collect();
        let codes = self.changes.edits(debug_tab::data(), inventory, busy);
        // (each row sent keeps the player's value while the game takes it, from now)
        let now = host_sys::time::now_ns();
        for i in sent.into_iter().filter(|&i| !self.changes.holds(i)) {
            if let Some(follow) = self.inventory.get_mut(i)
                && let Some(want) = follow.shown
            {
                follow.set(want, now);
            }
        }
        for code in codes {
            if let Err(e) = command::queue(i64::from(code)) {
                host_sys::log::warn(&format!("cheats: the action {code} is refused: {e}"));
            }
        }
    }
}

impl Mod for CheatsMod {
    fn start(&mut self, cx: &mut ModCx<'_>) -> Result<(), ModError> {
        self.reset_rows(cx);
        // (the knobs, the action and the list back to the game as shipped whenever the mod stops, a fault included)
        cx.journal().live(Live {
            what: "the cheats' knobs and the cheats' list".into(),
            undo: Box::new(|_, _| {
                Knobs::OFF.apply();
                tab::clear();
            }),
        });
        self.apply(cx);
        self.cheats = Self::load(cx)?;
        if let Some((cheats, _)) = &self.cheats {
            tab::publish(cheats);
        }
        Ok(())
    }

    fn frame(&mut self, cx: &mut ModCx<'_>) {
        self.switch_asked(cx);
        if self.rows.tools {
            self.frames = self.frames.wrapping_add(1);
            if self.frames >= FOLLOW_FRAMES || self.locked.is_none() {
                self.frames = 0;
                self.follow(cx, &game_core::travel::inventory());
            }
        }
        let Some((cheats, bases)) = self.cheats.as_mut() else { return };
        if !cheats.any_on() {
            return;
        }
        let held: u64 = if insert_menu_open() { 0 } else { cx.api.pad_hid().ok().flatten().unwrap_or(0) };
        let mut mem = ApiMemory { api: RefCell::new(&mut cx.api), bases: *bases };
        // (how each run ended is not logged: a cheat whose pointer is not there yet ends every frame until it is)
        let _ = cheats.frame(&mut mem, &held);
    }

    fn setting_changed(&mut self, cx: &mut ModCx<'_>, key: &str) {
        if let Some(code) = debug_tab::action_of(key, |k| Self::value(cx, k)) {
            if key == debug_tab::SET_TIME {
                // (the hour picked stands while the game takes it)
                let hour = Self::value(cx, debug_tab::CLOCK_HOUR);
                self.clock.set(hour, host_sys::time::now_ns());
            }
            Self::act(code);
            return;
        }
        if key.starts_with(debug_tab::INVENTORY_PREFIX) {
            if let Some(i) = debug_tab::data().rows.iter().position(|r| r.key == key) {
                self.inventory_changed(cx, i);
            }
            return;
        }
        match key {
            k if debug_tab::KEYS.contains(&k) => return,
            // (the tools can change progress: the Debug tab's Autosave, the developer area's setting, goes off with them)
            DEBUG_TOOLS
                if cx.settings().get_bool(DEBUG_TOOLS).unwrap_or(false)
                    && cx.settings().set_of(AUTOSAVE_MOD, AUTOSAVE_ROW, &SettingValue::Bool(false)).is_err() =>
            {
                host_sys::log::warn("cheats: the Autosave row could not be turned off with the cheats");
            }
            _ => {}
        }
        self.apply(cx);
        // (the double-tap switches flight with no menu open: a Link that starts to float needs a reason on screen)
        if key == NO_CLIP_FLIGHT && self.rows.tools {
            let said = notice::text(if self.rows.flight { notice::FLIGHT_ON } else { notice::FLIGHT_OFF });
            if let Err(e) = cx.api.notify(&said, Some("flight"), None) {
                host_sys::log::warn(&format!("cheats: the flight could not be said on screen: {e}"));
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const ON: Rows =
        Rows { tools: true, hearts: true, invincible: true, flight: true, camera: true, speed: 3, day_frozen: true };

    #[test]
    fn the_knobs_need_the_tools() {
        let k = Knobs::of(ON);
        let on = Knobs {
            hearts: true,
            invincible: true,
            flight: true,
            camera: true,
            speed: 200,
            day_frozen: true,
            actions: true,
        };
        assert_eq!(k, on);
        let off = Knobs::of(Rows { tools: false, ..ON });
        assert_eq!(off, Knobs::OFF, "the tools off put everything away");
    }

    /// (one test sets the game's knobs: they are the process's)
    #[test]
    fn the_knobs_reach_the_game_flight_and_the_tools_too() {
        Knobs::of(ON).apply();
        assert!(game_core::debug::flight(), "the flight row on, the tools on: Link flies");
        assert!(
            game_core::debug::tools_on() && game_core::debug::free_camera() && game_core::debug::hearts_protected()
        );
        assert!(game_core::debug::invincible(), "Invincible's row on, the tools on: the game turns hits away");
        assert_eq!(game_core::debug::speed_percent(), 200);
        assert!(game_core::debug::day_frozen(), "Freeze day passage's row on, the tools on: the clock stands still");
        Knobs::of(Rows { flight: false, ..ON }).apply();
        assert!(!game_core::debug::flight(), "the row off (the shortcut's landing): he lands");
        Knobs::OFF.apply();
        assert!(!game_core::debug::flight() && !game_core::debug::tools_on() && !game_core::debug::free_camera());
        assert!(!game_core::debug::invincible(), "the mod's stop: hits land again");
        assert!(!game_core::debug::day_frozen(), "... and the day passes");
        assert_eq!(game_core::debug::speed_percent(), 100);
    }

    #[test]
    fn a_row_follows_the_game_and_keeps_the_players_value_until_the_game_has_it() {
        let mut f = Follow::default();
        assert_eq!(f.next(0, false, 0), Some(0));
        assert_eq!(f.next(0, false, 1), None, "unchanged");
        f.set(3, 10);
        assert_eq!(f.next(0, true, 20), None, "edits still queued");
        assert_eq!(f.next(0, false, 30), None, "the game's counts not read again yet");
        assert_eq!(f.next(3, false, 40), None, "the game has it: the row shows it already");
        assert_eq!(f.next(2, false, 50), Some(2), "then the game's again");
        f.set(5, 60);
        assert_eq!(f.next(4, false, 60 + SETTLE_NS), Some(4), "the game never had it: its value after a while");
    }

    #[test]
    fn a_change_made_while_edits_are_out_is_worked_out_from_what_the_game_did() {
        let data = debug_tab::data();
        let at = |key: &str| data.rows.iter().position(|r| r.key == key).unwrap_or_else(|| panic!("{key} is a row"));
        let mut inventory = Inventory { counts: vec![Some(0); data.items.len()], ..Inventory::default() };
        let edit = |i: usize, amount: bool, have: i32, want: i32| {
            debug_tab::inventory_actions(i, amount, have, want, debug_tab::AMOUNT_MOST)
        };
        // a count the game caps: 30 asked of a bag of 20, then 29 and, before that goes, 25
        let bombs = at("inv_bombs");
        let item = data.rows[bombs].items[0];
        let mut c = Changes::default();
        c.hold(bombs, 30);
        inventory.read = 7;
        assert_eq!(c.edits(data, &inventory, false), edit(item, true, 0, 30), "the first goes at once");
        c.hold(bombs, 29);
        assert_eq!(c.edits(data, &inventory, true), Vec::<i32>::new(), "still queued");
        c.hold(bombs, 25);
        inventory.read = 9;
        assert_eq!(c.edits(data, &inventory, true), Vec::<i32>::new(), "still queued, however many reads");
        inventory.counts[item] = Some(20);
        inventory.read = 10;
        assert_eq!(
            c.edits(data, &inventory, false),
            Vec::<i32>::new(),
            "this read may have begun before the last edit"
        );
        inventory.read = 11;
        assert_eq!(c.edits(data, &inventory, false), edit(item, true, 20, 25), "from the 20 the game kept");

        // a thing had or not: checked and cleared again is two toggles once the first shows
        let sword = at("inv_kokiri_sword");
        let item = data.rows[sword].items[0];
        let mut c = Changes::default();
        c.hold(sword, 1);
        inventory.read = 20;
        assert_eq!(c.edits(data, &inventory, false), edit(item, false, 0, 1));
        c.hold(sword, 0);
        inventory.read = 21;
        assert_eq!(c.edits(data, &inventory, false), Vec::<i32>::new());
        inventory.counts[item] = Some(1);
        inventory.read = 22;
        assert_eq!(c.edits(data, &inventory, false), edit(item, false, 1, 0));
        // the relock in the counts: nothing to edit leaves nothing out
        inventory.counts[item] = Some(0);
        inventory.read = 24;
        assert_eq!(c.edits(data, &inventory, false), Vec::<i32>::new());
        assert_eq!(c.out, None);
    }

    #[test]
    fn rupees_asked_up_to_the_wallet_wait_for_the_counts_to_show_them() {
        // (999 rupees, 1000 asked of a wallet of 1000, then 500 before the game showed the 1000: a check of the rupees
        // at most 999 took the 999 for the 1000, the 500 was worked out from 999, and Link ended with 501)
        let data = debug_tab::data();
        let rupees = data.rows.iter().position(|r| r.key == debug_tab::RUPEES).expect("the rupees are a row");
        let item = data.rows[rupees].items[0];
        let mut inventory =
            Inventory { counts: vec![Some(0); data.items.len()], rupee_cap: Some(1000), ..Inventory::default() };
        inventory.counts[item] = Some(999);
        let mut c = Changes::default();
        c.hold(rupees, 1000);
        inventory.read = 7;
        let up = data.rows[rupees].actions(data, &inventory, 1000);
        assert!(!up.is_empty(), "the 1000 goes at once");
        assert_eq!(c.edits(data, &inventory, false), up);
        c.hold(rupees, 500);
        for read in 8..=10 {
            inventory.read = read;
            assert_eq!(
                c.edits(data, &inventory, false),
                Vec::<i32>::new(),
                "read {read}: the 1000 is not in the counts"
            );
        }
        inventory.counts[item] = Some(1000);
        inventory.read = 11;
        let down = data.rows[rupees].actions(data, &inventory, 500);
        assert_eq!(c.edits(data, &inventory, false), down, "the 500 from the 1000 the counts show");
    }

    #[test]
    fn an_overfull_balance_asked_down_to_the_wallet_waits_for_the_counts_to_show_it() {
        // (1001 rupees in a wallet of 1000, 1000 asked: one decrement. The balance read at most 1000 showed the 1000
        // before the decrement was made; the 500 asked next was worked out from the 1001, with a decrement of its own,
        // and Link ended with 499)
        let data = debug_tab::data();
        let rupees = row_at(debug_tab::RUPEES);
        let item = data.rows[rupees].items[0];
        let mut inventory =
            Inventory { counts: vec![Some(0); data.items.len()], rupee_cap: Some(1000), ..Inventory::default() };
        inventory.counts[item] = Some(1001);
        let mut c = Changes::default();
        c.hold(rupees, 1000);
        inventory.read = 7;
        let to_cap = data.rows[rupees].actions(data, &inventory, 1000);
        assert_eq!(to_cap.len(), 1, "one decrement");
        assert_eq!(c.edits(data, &inventory, false), to_cap);
        c.hold(rupees, 500);
        for read in 8..=10 {
            inventory.read = read;
            assert_eq!(
                c.edits(data, &inventory, false),
                Vec::<i32>::new(),
                "read {read}: the decrement is not in the counts"
            );
        }
        inventory.counts[item] = Some(1000);
        inventory.read = 11;
        let down = data.rows[rupees].actions(data, &inventory, 500);
        assert_eq!(c.edits(data, &inventory, false), down, "the 500 from the 1000 the counts show");
    }

    /// The counts `counts` as the Inventory page has them at their `read`th read.
    fn reading(counts: &[Option<i32>], read: u64) -> Inventory {
        Inventory { counts: counts.to_vec(), read, ..Inventory::default() }
    }

    /// The game's pouch as its item service shows it, on the stand-in host: a count a name (`items.pouchCount`), changed
    /// by the event action (`items.addOrRemove`: its delta, never below 0), at once or at the game's next update
    /// ([`Pouch::later`]); the Bomb Bag comes with 20 bombs. The edits are the game side's own
    /// (`game_core::debug::inventory_edit`, a bag given with its ammunition's weapon, a mask returning the others). Not
    /// kept: songs and bottles (the game's flags), the other bags' fill. A count's most ([`Pouch::cap`]) and an edit the
    /// game turns down ([`Pouch::refuse`]) are the test's to set.
    struct Pouch {
        counts: std::rc::Rc<RefCell<std::collections::BTreeMap<String, i32>>>,
        game: std::rc::Rc<RefCell<PouchGame>>,
    }

    /// How the fake game makes a pouch's change.
    #[derive(Default)]
    struct PouchGame {
        /// The changes taken wait for the game's next update ([`Pouch::update`]), here while `Some`.
        later: Option<Vec<(String, i32)>>,
        /// Counts the game keeps at most of.
        caps: std::collections::BTreeMap<String, i32>,
        /// The edits taken change nothing.
        refuse: bool,
    }

    impl PouchGame {
        /// One pouch event's change made.
        fn apply(&self, counts: &mut std::collections::BTreeMap<String, i32>, what: String, d: i32) {
            let most = |name: &str| self.caps.get(name).copied().unwrap_or(i32::MAX);
            if what == "Item_BombBag_Small" && d > 0 {
                // (a Bomb Bag comes with 20 bombs, as seen in the game: game_core::travel::AMMO_BAGS)
                let n = counts.entry("Item_Bomb".to_owned()).or_insert(0);
                *n = (*n + 20).min(most("Item_Bomb"));
            }
            let top = most(&what);
            let n = counts.entry(what).or_insert(0);
            *n = (*n + d).max(0).min(top);
        }
    }

    impl Pouch {
        const STACK: u64 = 0x8b00_0000;
        const COUNT_FN: u64 = 0x8d00_0000;
        const ADD_FN: u64 = 0x8d10_0000;

        fn new() -> Self {
            use game_core::layout::items as layout;
            use game_core::locations::{Location, fake as locations};
            use host_sys::call::CallResult;
            use host_sys::fake;
            fake::reset();
            locations::reset();
            fake::map(Self::STACK, 0x4000);
            // (each a slot that holds a pointer to something)
            let slots = Self::STACK + 0x3000;
            let named = [
                Location::items_pouch,
                Location::items_pouchState,
                Location::items_actorDb,
                Location::items_actorInfo,
                Location::items_pouchManager,
            ];
            for (k, at) in (0u64..).zip(named) {
                let slot = slots + 16 * k;
                fake::write(slot, &(slot + 8).to_le_bytes());
                fake::write(slot + 8, &1u64.to_le_bytes());
                locations::set(at, slot);
            }
            locations::set(Location::items_reasonScript, Self::STACK + 0x3800);
            let counts = std::rc::Rc::new(RefCell::new(std::collections::BTreeMap::new()));
            let game = std::rc::Rc::new(RefCell::new(PouchGame::default()));
            let name = |at: u64| {
                let bytes = fake::read(at, layout::POUCH_NAME_MAX);
                let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
                String::from_utf8_lossy(&bytes[..end]).into_owned()
            };
            let c = std::rc::Rc::clone(&counts);
            fake::add_function(Self::COUNT_FN, move |a| {
                let n = c.borrow().get(&name(a[1] + layout::COUNT_NAME)).copied().unwrap_or(0);
                CallResult { x0: u64::from(u32::try_from(n).unwrap_or(0)), ..CallResult::default() }
            });
            locations::set(Location::items_pouchCount, Self::COUNT_FN);
            let (c, g) = (std::rc::Rc::clone(&counts), std::rc::Rc::clone(&game));
            fake::add_function(Self::ADD_FN, move |a| {
                let event = a[0];
                let d = fake::read(event + layout::EVENT_DELTA.offset(), 4);
                let d = i32::from_le_bytes([d[0], d[1], d[2], d[3]]);
                let what = name(event + layout::EVENT_NAME);
                let mut game = g.borrow_mut();
                if game.refuse {
                    return CallResult::default();
                }
                if let Some(later) = game.later.as_mut() {
                    later.push((what, d));
                } else {
                    game.apply(&mut c.borrow_mut(), what, d);
                }
                CallResult::default()
            });
            locations::set(Location::items_addOrRemove, Self::ADD_FN);
            Pouch { counts, game }
        }

        /// From now the game makes a pouch's change at its next update, not the one that takes the edit (as a pouch
        /// event, a song's queued flag, the rupees' queued add).
        fn later(&self) {
            self.game.borrow_mut().later.get_or_insert_with(Vec::new);
        }

        /// The game's next update: the changes taken since made.
        fn update(&self) {
            let mut game = self.game.borrow_mut();
            let taken = game.later.as_mut().map(std::mem::take).unwrap_or_default();
            for (what, d) in taken {
                game.apply(&mut self.counts.borrow_mut(), what, d);
            }
        }

        /// The game keeps at most `most` of `name` (a bag's or a wallet's cap).
        fn cap(&self, name: &str, most: i32) {
            self.game.borrow_mut().caps.insert(name.to_owned(), most);
        }

        /// The edits taken from now change nothing (`true`), or again what they ask (`false`).
        fn refuse(&self, refuse: bool) {
            self.game.borrow_mut().refuse = refuse;
        }

        /// Link holds `n` of `name`, as the save had it.
        fn set(&self, name: &str, n: i32) {
            self.counts.borrow_mut().insert(name.to_owned(), n);
        }

        fn guest(f: impl FnOnce(&mut guest::GuestCtx<'_>)) {
            let mut raw = guest::Ctx::zeroed();
            raw.x[31] = Self::STACK + 0x2000;
            f(&mut guest::GuestCtx::new(&mut raw));
        }

        /// The Inventory page's counts, as Link's update reads them.
        fn counts(&self) -> Vec<Option<i32>> {
            let mut out = Vec::new();
            Self::guest(|g| {
                out = game_core::travel::INVENTORY_ITEMS.iter().map(|n| game_core::travel::item_count(g, n)).collect();
            });
            out
        }

        /// The count of one item, by the game's reading.
        fn count(&self, name: &str) -> i32 {
            let mut out = None;
            Self::guest(|g| out = game_core::travel::item_count(g, name));
            out.unwrap_or(-1)
        }

        /// The game takes the edits, one at each of Link's updates.
        fn take(&self, codes: &[i32]) {
            for &code in codes {
                let Some(game_core::debug::Action::Inventory { item, op }) = game_core::debug::Action::from_code(code)
                else {
                    panic!("{code} is no inventory edit")
                };
                Self::guest(|g| {
                    game_core::debug::inventory_edit(g, item, op);
                });
            }
        }
    }

    /// The held changes made, as the mod makes them: the edits it sends, taken by the game (and made at its next update),
    /// the counts read again (twice: the later read began after the last edit), until it sends none.
    fn settle(c: &mut Changes, pouch: &Pouch) {
        settle_from(c, pouch, 1);
    }

    /// [`settle`] from the counts' read `from` on.
    fn settle_from(c: &mut Changes, pouch: &Pouch, from: u64) {
        let data = debug_tab::data();
        for read in (from..from + 40).step_by(2) {
            let codes = c.edits(data, &reading(&pouch.counts(), read), false);
            if codes.is_empty() && c.out.is_none() && c.held.is_empty() {
                return;
            }
            pouch.take(&codes);
            pouch.update();
        }
        panic!("the changes never settled");
    }

    fn row_at(key: &str) -> usize {
        let data = debug_tab::data();
        data.rows.iter().position(|r| r.key == key).unwrap_or_else(|| panic!("{key} is a row"))
    }

    #[test]
    fn a_bow_and_then_its_quiver_asked_while_the_game_takes_nothing_both_arrive() {
        // (#2980: the game's pause menu up, the Fairy Bow checked, then Quiver chosen: both edits worked out from the one
        // read of the counts. The Bow comes with the Quiver its arrows need, so the Quiver's edit, made after it, must
        // not take that Quiver away.)
        let pouch = Pouch::new();
        let mut c = Changes::default();
        c.hold(row_at("inv_bow"), 1);
        c.hold(row_at("inv_quiver"), 1);
        settle(&mut c, &pouch);
        assert_eq!(pouch.count("Weapon_Range_Bow"), 1);
        assert_eq!(pouch.count("Item_Quiver_Small"), 1, "the Quiver asked for, which the Bow came with");
        assert_eq!(pouch.counts.borrow().get("Item_Quiver_Small"), Some(&1));

        // a thing taken away by an earlier edit of the same batch stays away when asked away
        let mut c = Changes::default();
        c.hold(row_at("inv_quiver"), 0);
        c.hold(row_at("inv_bow"), 0);
        settle(&mut c, &pouch);
        assert_eq!((pouch.count("Weapon_Range_Bow"), pouch.count("Item_Quiver_Small")), (0, 0));

        // counts read before the Bow's edit showed (the game makes a pouch's change after it takes the edit): the
        // Quiver's edit worked out from them still asks for the Quiver, not the opposite of what Link then holds
        let pouch = Pouch::new();
        let before = pouch.counts();
        let mut c = Changes::default();
        c.hold(row_at("inv_bow"), 1);
        settle(&mut c, &pouch);
        let mut c = Changes::default();
        c.hold(row_at("inv_quiver"), 1);
        pouch.take(&c.edits(debug_tab::data(), &reading(&before, 1), false));
        assert_eq!(pouch.count("Item_Quiver_Small"), 1, "the Quiver, from counts that did not show it yet");
    }

    #[test]
    fn changes_waiting_reach_the_game_in_the_order_made() {
        // (the Mask of Truth chosen, then the Keaton Mask, while the game took nothing: a mask given returns the other,
        // so the one asked last is the one Link must hold)
        let pouch = Pouch::new();
        let data = debug_tab::data();
        let (truth, keaton) = (row_at("inv_mask_truth"), row_at("inv_mask_keaton"));
        for (first, last) in [(truth, keaton), (keaton, truth)] {
            let mut c = Changes::default();
            c.hold(first, 1);
            c.hold(last, 1);
            settle(&mut c, &pouch);
            let held = |row: usize| pouch.count(&data.items[data.rows[row].items[0]].pouch);
            assert_eq!((held(last), held(first)), (1, 0), "{}: the last asked", data.rows[last].key);
        }
        // a row changed again goes after the rows changed since (from none held)
        let pouch = Pouch::new();
        let held = |row: usize| pouch.count(&data.items[data.rows[row].items[0]].pouch);
        let mut c = Changes::default();
        c.hold(keaton, 1);
        c.hold(truth, 1);
        c.hold(keaton, 1);
        settle(&mut c, &pouch);
        assert_eq!((held(keaton), held(truth)), (1, 0), "the Keaton Mask, asked again last");

        // the Mask of Truth asked, then the Keaton Mask (held) put away: the Truth's edit returned it already, and its
        // relock must not give it back
        let mut c = Changes::default();
        c.hold(truth, 1);
        c.hold(keaton, 0);
        settle(&mut c, &pouch);
        assert_eq!((held(truth), held(keaton)), (1, 0), "the Mask of Truth alone");

        // the Keaton Mask held: the Mask of Truth asked, then the Keaton Mask cleared and checked again (as it is, when
        // asked): the Truth's edit returns it, so it is given again after
        let mut c = Changes::default();
        c.hold(keaton, 1);
        settle(&mut c, &pouch);
        c.hold(truth, 1);
        c.hold(keaton, 0);
        c.hold(keaton, 1);
        settle(&mut c, &pouch);
        assert_eq!((held(keaton), held(truth)), (1, 0), "the Keaton Mask, asked last");

        // counts read before the Mask of Truth's edit showed: the Keaton Mask's relock, worked out from them, leaves it
        // returned
        let pouch = Pouch::new();
        let held = |row: usize| pouch.count(&data.items[data.rows[row].items[0]].pouch);
        let mut c = Changes::default();
        c.hold(keaton, 1);
        settle(&mut c, &pouch);
        let before = pouch.counts();
        let mut c = Changes::default();
        c.hold(truth, 1);
        settle(&mut c, &pouch);
        let mut c = Changes::default();
        c.hold(keaton, 0);
        pouch.take(&c.edits(data, &reading(&before, 1), false));
        assert_eq!((held(truth), held(keaton)), (1, 0), "the Mask of Truth, from counts that showed the Keaton Mask");
    }

    #[test]
    fn an_amount_asked_after_the_bag_it_needs_is_the_amount_asked() {
        // (the Bomb Bag chosen, then Bombs set to 10, while the game took nothing: the bag comes with 20, and the 10 is
        // worked out from a count of 0)
        let pouch = Pouch::new();
        let mut c = Changes::default();
        c.hold(row_at("inv_bomb_bag"), 1);
        c.hold(row_at("inv_bombs"), 10);
        settle(&mut c, &pouch);
        assert_eq!(pouch.count("Item_BombBag_Small"), 1);
        assert_eq!(pouch.count("Item_Bomb"), 10, "the bombs asked for");
    }

    #[test]
    fn a_thing_given_and_taken_back_before_the_game_shows_it_ends_taken_back() {
        // (#2980: the game makes a pouch's change at a later update than the one that takes the edit. The Kokiri Sword
        // checked, then cleared before the game's counts showed it: the relock worked out from those counts made no
        // edit, and the sword came after)
        let pouch = Pouch::new();
        pouch.later();
        let data = debug_tab::data();
        let sword = row_at("inv_kokiri_sword");
        let name = &data.items[data.rows[sword].items[0]].pouch;
        let mut c = Changes::default();
        c.hold(sword, 1);
        let codes = c.edits(data, &reading(&pouch.counts(), 1), false);
        assert!(!codes.is_empty(), "the unlock goes at once");
        pouch.take(&codes);
        for read in 2..=4 {
            assert_eq!(c.edits(data, &reading(&pouch.counts(), read), false), Vec::<i32>::new(), "read {read}");
        }
        c.hold(sword, 0);
        assert_eq!(
            c.edits(data, &reading(&pouch.counts(), 5), false),
            Vec::<i32>::new(),
            "nothing while the unlock is not shown"
        );
        pouch.update();
        settle_from(&mut c, &pouch, 6);
        assert_eq!(pouch.count(name), 0, "the sword taken back, as asked last");
    }

    #[test]
    fn an_amount_changed_again_before_the_game_shows_the_first_is_the_amount_asked_last() {
        // (Bombs set to 30, then to 10 before the game's counts showed the 30: the 10 worked out from a count of 0 was a
        // +10, and Link ended with 40)
        let pouch = Pouch::new();
        pouch.set("Item_BombBag_Small", 1);
        pouch.later();
        let data = debug_tab::data();
        let bombs = row_at("inv_bombs");
        let mut c = Changes::default();
        c.hold(bombs, 30);
        let codes = c.edits(data, &reading(&pouch.counts(), 1), false);
        assert!(!codes.is_empty(), "the 30 goes at once");
        pouch.take(&codes);
        for read in 2..=4 {
            assert_eq!(c.edits(data, &reading(&pouch.counts(), read), false), Vec::<i32>::new(), "read {read}");
        }
        c.hold(bombs, 10);
        assert_eq!(
            c.edits(data, &reading(&pouch.counts(), 5), false),
            Vec::<i32>::new(),
            "nothing while the 30 is not shown"
        );
        pouch.update();
        settle_from(&mut c, &pouch, 6);
        assert_eq!(pouch.count("Item_Bomb"), 10, "the 10 asked last");
    }

    #[test]
    fn an_edit_the_game_turns_down_holds_the_next_change_a_while_not_for_ever() {
        // (an edit that never shows in the counts: the next change waits while it still may, a few reads, then goes)
        let pouch = Pouch::new();
        pouch.later();
        let data = debug_tab::data();
        let (sword, beans) = (row_at("inv_kokiri_sword"), row_at("inv_magic_beans"));
        let mut c = Changes::default();
        c.hold(sword, 1);
        pouch.refuse(true);
        pouch.take(&c.edits(data, &reading(&pouch.counts(), 1), false));
        pouch.refuse(false);
        c.hold(beans, 5);
        let mut went = None;
        for read in 2..=20 {
            let codes = c.edits(data, &reading(&pouch.counts(), read), false);
            if !codes.is_empty() {
                went = Some(read);
                pouch.take(&codes);
                break;
            }
        }
        let went = went.expect("the next change goes once the first can no longer show");
        assert!(went >= 5, "the beans went at read {went}, while the sword could still show");
        assert!(went <= 13, "the beans went at read {went}: about 3 s of reads after the sword's");
        pouch.update();
        assert_eq!((pouch.count("Weapon_Sword_Kokiri"), pouch.count("Item_MagicBean")), (0, 5));
    }

    #[test]
    fn an_amount_the_game_caps_lets_the_next_change_go_once_the_counts_hold_still() {
        // (Bombs set to 30 with a bag of 20, then to 10 before the game's counts showed the 20: the next change waits for
        // the cap to show, then goes at once, not after the wait for an edit the game turned down)
        let pouch = Pouch::new();
        pouch.set("Item_BombBag_Small", 1);
        pouch.cap("Item_Bomb", 20);
        pouch.later();
        let data = debug_tab::data();
        let bombs = row_at("inv_bombs");
        let mut c = Changes::default();
        c.hold(bombs, 30);
        pouch.take(&c.edits(data, &reading(&pouch.counts(), 1), false));
        assert_eq!(c.edits(data, &reading(&pouch.counts(), 2), true), Vec::<i32>::new(), "still queued");
        assert_eq!(c.edits(data, &reading(&pouch.counts(), 3), false), Vec::<i32>::new());
        c.hold(bombs, 10);
        assert_eq!(
            c.edits(data, &reading(&pouch.counts(), 4), false),
            Vec::<i32>::new(),
            "nothing while the 30 is not shown"
        );
        pouch.update();
        assert_eq!(pouch.count("Item_Bomb"), 20, "the bag's cap");
        assert_eq!(c.edits(data, &reading(&pouch.counts(), 5), false), Vec::<i32>::new(), "the 20 shown once");
        let codes = c.edits(data, &reading(&pouch.counts(), 6), false);
        assert!(!codes.is_empty(), "the 20 shown twice: the 10 goes");
        pouch.take(&codes);
        pouch.update();
        settle_from(&mut c, &pouch, 7);
        assert_eq!(pouch.count("Item_Bomb"), 10, "the 10 asked last");
    }

    #[test]
    fn the_manifest() {
        let m = crate::manifest();
        assert_eq!(m.id, ID);
        for p in ["memory.read", "memory.write", "input.read", "storage", "ui.hud"] {
            assert!(m.permissions.contains(&p), "{p}");
        }
        assert_eq!(m.settings.first().map(|s| s.key.as_ref()), Some(DEBUG_TOOLS));
    }

    #[test]
    fn files_are_grouped_by_their_mod() {
        let f = |owner: &str, name: &str| CheatFile {
            owner: owner.into(),
            path: PathBuf::from(format!("/m/{owner}/cheats/{name}")),
        };
        let files = Files { files: vec![f("A", "x.txt"), f("A", "y.txt"), f("B", "x.txt")] };
        assert_eq!(files.mods(), ["A", "B"]);
        assert_eq!(files.cheat_files("A"), Some(vec!["x.txt".to_owned(), "y.txt".to_owned()]));
        assert_eq!(files.cheat_files("C"), None);
        assert_eq!(files.read("C", "x.txt").map_err(|e| e.code()), Err("cheats.read"));
    }
}
