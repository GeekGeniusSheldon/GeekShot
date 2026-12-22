//! The mods' own hook sites, the unsafe tier (the Modding API spec's 8.3; docs/modding/unsafe.md): a manifest
//! mod's `sites.toml`, rows in the format of the game's own tables, found when the game is built (where an entry for
//! the build says, or by their signatures) and hooked by the same placement and the same mid IR as the game's own
//! sites. `Longshot.exe mod sites port` (modtool) finds them in another build.
//!
//! - [`parse_mod_table`]: a mod's table checked whole with the mods' rules (below);
//! - [`place_mods`]: each mod's sites found in main's code and placed against the lift, **each mod whole or not at
//!   all**: one site that resolves zero or several times (and `builds` does not settle it), or does not fit the lift,
//!   leaves every site of that mod out, and the mod "is not available for your game version". That is the mod's
//!   failure, not the build's: the lift goes on. What happened is the game folder's `mod_sites.txt`
//!   ([`ModPlacement::list`]), which `api::services::hooks` reads at the start.
//!
//! A mod's site is a numbered slot of the game side's pool (`game_sites::modsite`), not a flag and a slot of its own
//! (a built-in table's row's): the game side is built before any mod is known. Slot `k` is placed as a site named `modsite.s<k>`, so its hook
//! tests `hos_site_on_modsite_s<k>` and calls `hos_site_fn_modsite_s<k>` (the pool's trampoline, which calls
//! `hos_modsite_call(c, k)`), and a data rule reads `hos_modsite_value_<k>`: the same forms, code and checks as every
//! site of the game's, with nothing of the edits changed.
//!
//! The mods' rules, on top of the format's, so that a mod's script is never called where it cannot be asked in order
//! (docs/dev/reference/hooks.md, who may change the outcome):
//!
//! - the one format of every owner's sites (`format = 1`, read by site-table's [`crate::parse_rows`]): each row the
//!   site, with where it is in each build it lists (`builds.<id> = { fn = "f_...", ... }`);
//! - no `value`, `engine`, `kind` or `module`, and no `[[value]]` or `[[table]]`; no `point`, `within`, `fingerprint`
//!   or `require`; an entry holds only `fn`, `offset`, `signature`, `signature_offset`, `guards` and `args`. In a
//!   build it lists, the site is where its entry says, its signature (when it has one) checked there; in any other,
//!   its signature finds it, exactly once;
//! - the forms `entry`, `return`, `after`, `before`, `branch` and `allow`;
//! - a `worker` site is an event or a data rule (`mul_f32`, `scale_f32` over its slot's value): never a filter, a
//!   branch, an allow or a `can_return`;
//! - every argument named, at most 8; at most 32 sites a mod, [`SLOTS`] slots in all.
//!
//! A row may instead hook one of the game's own sites by its name (`site = "items.pouchAdd"`, with a `name` of its own
//! and a `doc`, nothing else). Its thread, form and arguments are that site's; the build takes it where this build
//! places that site as a callback site that is not an outcome site on a worker thread. Its list row has no slot and
//! names the site (the engine column).
//!
//! A table may also name **functions of the game the mod calls** (`[[function]]`, `longshot/hooks`' `call`, the
//! permission `hooks.call`). A function is no hook: nothing is placed in the code. It is found as a site is (its
//! `builds` entry, else its signature exactly once; its guards), must be the entry of a lifted function, and is listed
//! with its address for the game to call. It holds `name`, `doc`, `signature`, `signature_offset`, `guards`, `args`,
//! `returns` and `builds`; its arguments go in `x0` to `x8` and `s0`/`d0` to `s7`/`d7`, its results come back from
//! `x0`/`w0` and `s0`/`d0` to `s3`/`d3`.
//!
//! Two mods' sites (or two of one mod's) at one point (the same function, form and offset, one thread and
//! `can_return`, neither a data rule, their registers read one way, at most 8 together) share one slot and one hook:
//! the game calls their listeners in the list's order, one chain.

use crate::code::{Lift, Space};
use crate::place::{Placed, Point, place};
use crate::resolve::{Found, Location};
use crate::table::{self, Arg, Form, Kind, RegClass, Rule, Shape, Site, TableError, Thread};
use cfg::plan::Plan;
use image::Image;
use site_table::host::{HostList, HostValue};
use site_table::{LISTED_ARG_MAX, LISTED_NAME_MAX, Row, check_row, for_build, found_alone, parse_rows};
use std::collections::{BTreeMap, BTreeSet};
use toml::{Table, Value};

/// A mod's table's name, beside its `mod.toml`.
pub const TABLE: &str = "sites.toml";
/// Its format: every owner's sites' one.
pub const FORMAT: i64 = crate::table::FORMAT;
/// The most sites one mod declares.
pub const SITES_A_MOD: usize = 32;
/// The most arguments a mod's site reads (`game_sites::modsite::ARGS`).
pub const MOD_ARGS: usize = 8;
/// Slots in the game side's pool (`game_sites::modsite::SLOTS`).
pub const SLOTS: usize = 256;
/// The most arguments a function to call takes: `x0` to `x8` and `s0` to `s7`, a register each.
const CALL_ARGS: usize = 17;
/// The keys of a `[[function]]` row.
const FUNCTION_KEYS: [&str; 8] =
    ["name", "doc", "signature", "signature_offset", "guards", "args", "returns", "builds"];
/// The permission a mod with a function to call asks for.
pub const HOOKS_CALL: &str = "hooks.call";
/// The list's name, in gen/ and in the game folder.
pub const LIST_NAME: &str = "mod_sites.txt";
/// The list's format (2: the engine column; `api::services::hooks` reads 1 too).
pub const LIST_FORMAT: u32 = 2;
/// A table of this many bytes or more is not read.
pub const TABLE_MAX: usize = 1 << 20;

const LIST_HEADER: &str = "the mods' own hook sites this game was built with (longshot-builder): mod, hash, site, slot, \
                           thread, shape, at, can_return, rule, args, engine, note; a function to call: mod, hash, \
                           name, \"call\", function, args, returns, note";
const MOD_FORMS: [Form; 6] = [Form::Entry, Form::Return, Form::After, Form::Before, Form::Branch, Form::Allow];
const ENGINE_KEYS: [&str; 3] = ["site", "name", "doc"];

/// A taken mod's table, as the build hands it to the lift: its id, its code's hash (`sha256:` and the hex of its
/// `sites.toml`, the one its acceptance keeps), and the table's text.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ModTable {
    /// The mod's id (`owner/name`).
    pub id: String,
    /// Its code's hash.
    pub hash: String,
    /// Its `sites.toml`.
    pub text: String,
}

/// One row of a mod's table, checked.
#[derive(Clone, Debug, PartialEq)]
pub enum ModSite {
    /// A site of the mod's own: in a build its `builds` lists, where its entry says; elsewhere found by its signature.
    Own {
        /// The site as its signature finds it in any build (its `function` a placeholder until it is found), else as
        /// the first build it lists has it: for its name, form and arguments' names.
        site: Box<Site>,
        /// Its row as written, `builds` and all ([`ModSite::in_build`]).
        row: Table,
    },
    /// A function of the game the mod calls: found as a site of its own is, never hooked.
    Function {
        /// The function as its signature finds it (or the first build it lists has it), read as an entry site's.
        site: Box<Site>,
        /// Its row as a site's, `builds` and all, without `returns`.
        row: Table,
        /// The registers its results come back in.
        returns: Vec<Arg>,
    },
    /// One of the game's own sites, by its name.
    Engine {
        /// Its name in the mod's calls.
        name: String,
        /// The game's site it hooks.
        target: String,
    },
}

impl ModSite {
    /// A site of the mod's own as build `build_id` has it, checked with the mods' rules: `(site, located)`, located when
    /// its entry for the build says where it is (else its function is to be found by its signature). An error when the
    /// build has no place for it, or a row that names one of the game's sites.
    pub fn in_build(&self, build_id: &str) -> Result<(Site, bool), String> {
        let (ModSite::Own { row, .. } | ModSite::Function { row, .. }) = self else {
            return Err("one of the game's sites, not the mod's own".into());
        };
        let (merged, located) =
            for_build(row, build_id)?.ok_or("no builds entry for this game build, and no signature to find it by")?;
        let site = if matches!(self, ModSite::Function { .. }) {
            let site = mod_site(merged, CALL_ARGS)?;
            call_registers(&site.args)?;
            site
        } else {
            mod_site(merged, MOD_ARGS)?
        };
        Ok((site, located))
    }

    /// The permission its row needs at the build: a site of the mod's own `hooks.unsafe`; one of the game's sites by
    /// name `hooks.observe` (a filter's listener needs `hooks.change`, which the game checks when it listens); a
    /// function to call `hooks.call`.
    pub fn tier(&self) -> &'static str {
        match self {
            ModSite::Own { .. } => "hooks.unsafe",
            ModSite::Engine { .. } => "hooks.observe",
            ModSite::Function { .. } => HOOKS_CALL,
        }
    }

    /// Its name in the mod's calls.
    pub fn name(&self) -> &str {
        match self {
            ModSite::Own { site, .. } | ModSite::Function { site, .. } => &site.name,
            ModSite::Engine { name, .. } => name,
        }
    }
}

/// Whether `id` is a mod's id the list may name: `owner/name`, each 1 to 64 of `a-z` and `0-9`, one of `-`, `_`, `.`
/// between them (the manifest reader's rule), so no id writes a line of its own into the list.
pub fn mod_id_valid(id: &str) -> bool {
    let part = |p: &str| {
        let b = p.as_bytes();
        !b.is_empty()
            && b.len() <= 64
            && b[0].is_ascii_alphanumeric()
            && b[b.len() - 1].is_ascii_alphanumeric()
            && b.iter().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || matches!(c, b'-' | b'_' | b'.'))
            && !b.windows(2).any(|w| !w[0].is_ascii_alphanumeric() && !w[1].is_ascii_alphanumeric())
    };
    matches!(id.split_once('/'), Some((o, n)) if part(o) && part(n))
}

fn engine_row(raw: &Table) -> Result<ModSite, String> {
    let mut unknown: Vec<&str> = raw.keys().map(String::as_str).filter(|k| !ENGINE_KEYS.contains(k)).collect();
    if !unknown.is_empty() {
        unknown.sort_unstable();
        return Err(format!(
            "{}: a row that names one of the game's sites (site = \"...\") holds only site, name and doc: its form, \
             thread and arguments are the game's site's",
            unknown.join(", ")
        ));
    }
    let target = raw.get("site").and_then(Value::as_str).unwrap_or_default();
    let name = raw.get("name").map_or(Some(target), Value::as_str).unwrap_or_default();
    for (what, v) in [("site", target), ("name", name)] {
        if !table::is_name(v) {
            return Err(format!(
                "{what} {v:?}: dot-separated words, each a lower-case letter then letters and digits (items.pouchAdd)"
            ));
        }
    }
    if raw.get("doc").is_some_and(|d| !d.is_str()) {
        return Err("doc: a line saying what it is for".into());
    }
    Ok(ModSite::Engine { name: name.into(), target: target.into() })
}

/// The keys of a mod's entry for one build.
const MOD_ENTRY_KEYS: [&str; 6] = ["fn", "offset", "signature", "signature_offset", "guards", "args"];

/// One site as a build has it (its row merged with its entry, [`for_build`]), checked with the format's rules and the
/// mods', with at most `most` arguments.
fn mod_site(merged: Table, most: usize) -> Result<Site, String> {
    let mut plain = merged;
    // (a rule's value is its slot's)
    if plain.contains_key("rule") {
        plain.insert("value".into(), Value::String("modsite".into()));
    }
    let site = table::check_site(&plain, None)?;
    let Some(c) = site.code() else { return Err("a mod's site is code".into()) };
    if !MOD_FORMS.contains(&c.form) {
        let forms: Vec<&str> = MOD_FORMS.iter().map(|f| f.name()).collect();
        return Err(format!(
            "at = \"{}\" is the engine's (replace does an instruction's work, a jump needs the lift's flags kept): a \
             mod's site is at {}",
            c.form.name(),
            forms.join(", ")
        ));
    }
    if site.shape == Shape::Data {
        if !matches!(c.rule.as_ref().map(|r| r.rule), Some(Rule::MulF32 | Rule::ScaleF32)) {
            return Err("a mod's data rule is one of mul_f32, scale_f32 (over its slot's value)".into());
        }
    } else if c.rule.is_some() {
        return Err("a rule is a data rule (shape = \"data\")".into());
    }
    if site.thread == Thread::Worker && site.shape != Shape::Data && (c.form.changes_outcome() || c.can_return) {
        return Err(format!(
            "a worker site's listener is told at the next frame, so it cannot answer: {} is for a serial site (or an \
             engine feature's, never a mod's; docs/dev/reference/hooks.md, who may change the outcome)",
            if c.can_return { "can_return".to_string() } else { format!("at = \"{}\"", c.form.name()) }
        ));
    }
    if site.args.len() > most {
        return Err(format!("at most {most} arguments"));
    }
    if site.args.iter().any(|a| a.name.is_none()) {
        return Err("each argument is named (<register>:<type>:<name>): the names are its listener's fields".into());
    }
    Ok(site)
}

/// One `[[site]]` of a mod's table checked (its row, as [`parse_rows`] took it): its site, or what is wrong (the
/// message the build and the Mods tab say). Each build it lists is checked as that build has it, and the site as its
/// signature finds it in any other.
pub fn check_mod_site(raw: &Value) -> Result<ModSite, String> {
    let raw = raw.as_table().ok_or("a site is a table")?;
    if raw.contains_key("site") {
        return engine_row(raw);
    }
    own_row(raw, MOD_ARGS)
}

/// A row of the mod's own checked, its sites with at most `most` arguments.
fn own_row(raw: &Table, most: usize) -> Result<ModSite, String> {
    check_row(raw)?;
    let not_mods = [
        ("value", "a mod's data rule reads its own slot's value (hooks.setValue), never a host value"),
        ("engine", "a site with an engine callback is a built-in table's; a mod's script listens to its own sites"),
        ("kind", "a mod's site is found by its signature (vslot sites are the engine's)"),
        ("module", "a mod's site is in the game's main"),
        ("point", "a mod's site is at an offset from its function's entry (anchors are the game's tables' for now)"),
        ("within", "a mod's site is found by its own signature or entry (anchors are the game's tables' for now)"),
        ("fingerprint", "a mod's site is found by its signature (fingerprints are the game's tables' for now)"),
        ("require", "a mod's site is always required: one with no place leaves its mod out"),
    ];
    if let Some((k, why)) = not_mods.iter().find(|(k, _)| raw.contains_key(*k)) {
        return Err(format!("{k}: {why}"));
    }
    // (by build key: the first site below is the lowest build's, whatever order the file has them in)
    let mut builds: Vec<(String, Table)> = raw
        .get("builds")
        .and_then(Value::as_table)
        .map(|b| b.iter().filter_map(|(k, v)| Some((k.clone(), v.as_table()?.clone()))).collect())
        .unwrap_or_default();
    builds.sort_by(|a, b| a.0.cmp(&b.0));
    for (k, e) in &builds {
        if let Some(bad) = e.keys().find(|key| !MOD_ENTRY_KEYS.contains(&key.as_str())) {
            return Err(format!("builds.{k}: {bad}: a mod's entry for a build holds {}", MOD_ENTRY_KEYS.join(", ")));
        }
    }
    let mut first: Option<Site> = None;
    for (k, _) in &builds {
        let (merged, _) = for_build(raw, k)?.ok_or_else(|| format!("builds.{k}: not read"))?;
        let s = mod_site(merged, most).map_err(|e| format!("in build {k}: {e}"))?;
        first.get_or_insert(s);
    }
    let alone = found_alone(raw).map(|m| mod_site(m, most)).transpose()?;
    let site = alone.or(first).ok_or(
        "a mod's site is found by its signature (with its offset when its form is at one), or where its entry for a \
         build says (builds.<build> = { fn = \"f_...\" })",
    )?;
    Ok(ModSite::Own { site: Box::new(site), row: raw.clone() })
}

/// Whether `args` are registers a call can set: `x0` to `x8` (or `w`), `s0` to `s7` (or `d`), each once.
fn call_registers(args: &[Arg]) -> Result<(), String> {
    let mut seen = BTreeSet::new();
    for a in args {
        let (integer, n) = bank(a);
        if n > if integer { 8 } else { 7 } {
            return Err(format!(
                "{a}: a call's arguments go in x0 to x8 (or w0 to w8) and s0 to s7 (or d0 to d7), never on the stack"
            ));
        }
        if !seen.insert((integer, n)) {
            return Err(format!("{a}: two arguments in one register"));
        }
    }
    Ok(())
}

/// A function's `returns`: named registers a call reads back, `x0`/`w0` and `s0`/`d0` to `s3`/`d3`, each once, no name
/// an argument has (a call's answer holds both).
fn call_returns(raw: Option<&Value>, args: &[Arg]) -> Result<Vec<Arg>, String> {
    let list = match raw {
        None => return Ok(Vec::new()),
        Some(Value::Array(list)) => list,
        Some(_) => return Err("returns: a list of <register>:<type>:<name>, as [\"w0:i32:count\"]".into()),
    };
    let mut names: BTreeSet<String> = args.iter().filter_map(|a| a.name.clone()).collect();
    let mut seen = BTreeSet::new();
    let mut out = Vec::new();
    for v in list {
        let a = Arg::parse(v.as_str().ok_or("returns: each is a string, as \"w0:i32:count\"")?)?;
        let (integer, n) = bank(&a);
        if n > if integer { 0 } else { 3 } {
            return Err(format!("returns: {a}: a result is in x0 (or w0) or s0 to s3 (or d0 to d3)"));
        }
        if !seen.insert((integer, n)) {
            return Err(format!("returns: {a}: two results in one register"));
        }
        let Some(name) = a.name.clone() else { return Err(format!("returns: {a}: each result is named")) };
        if !names.insert(name.clone()) {
            return Err(format!("returns: {name}: an argument or another result has that name"));
        }
        out.push(a);
    }
    Ok(out)
}

/// Whether the names of a function's arguments and results are ones the game reads from the list.
fn call_names(args: &[Arg], returns: &[Arg]) -> Result<(), String> {
    match args.iter().chain(returns).filter_map(|a| a.name.as_deref()).find(|n| n.len() > LISTED_ARG_MAX) {
        Some(n) => Err(format!("{n}: an argument's or a result's name is at most {LISTED_ARG_MAX} characters")),
        None => Ok(()),
    }
}

/// One `[[function]]` of a mod's table checked: found as an entry site of the mod's own is, with the same rules.
pub fn check_mod_function(raw: &Value) -> Result<ModSite, String> {
    let raw = raw.as_table().ok_or("a function is a table")?;
    if let Some(k) = raw.keys().find(|k| !FUNCTION_KEYS.contains(&k.as_str())) {
        return Err(format!("{k}: a function holds {}", FUNCTION_KEYS.join(", ")));
    }
    let mut row = raw.clone();
    row.remove("returns");
    for (k, v) in [("at", "entry"), ("shape", "event"), ("thread", "serial")] {
        row.insert(k.into(), Value::String(v.into()));
    }
    let ModSite::Own { site, row } = own_row(&row, CALL_ARGS)? else {
        return Err("a function is the mod's own".into());
    };
    if site.name.len() > LISTED_NAME_MAX {
        return Err(format!("name: at most {LISTED_NAME_MAX} characters"));
    }
    call_registers(&site.args)?;
    let returns = call_returns(raw.get("returns"), &site.args)?;
    call_names(&site.args, &returns)?;
    // (each build's too: an entry may move the registers, or name the arguments anew)
    for (k, _) in row.get("builds").and_then(Value::as_table).into_iter().flatten() {
        let (merged, _) = for_build(&row, k)?.ok_or_else(|| format!("builds.{k}: not read"))?;
        let args = mod_site(merged, CALL_ARGS)?.args;
        call_registers(&args)
            .and_then(|()| call_returns(raw.get("returns"), &args))
            .and_then(|returns| call_names(&args, &returns))
            .map_err(|e| format!("in build {k}: {e}"))?;
    }
    Ok(ModSite::Function { site, row, returns })
}

/// A table's `[[function]]`s as written, none when it has none (or is no TOML, which [`parse_rows`] says).
fn written_functions(text: &str, place: &str) -> Result<Vec<Value>, TableError> {
    match text.parse::<Table>().ok().and_then(|mut doc| doc.remove("function")) {
        None => Ok(Vec::new()),
        Some(Value::Array(list)) => Ok(list),
        Some(_) => Err(TableError {
            place: place.into(),
            site: None,
            what: "function is an array of tables ([[function]])".into(),
        }),
    }
}

/// A table's `[[function]]`s, each checked, as the site row it is found by (what `mod sites port` looks for).
pub fn function_rows(text: &str, place: &str) -> Result<Vec<Table>, TableError> {
    written_functions(text, place)?
        .iter()
        .map(|f| match check_mod_function(f) {
            Ok(ModSite::Function { row, .. }) => Ok(row),
            other => Err(TableError {
                place: place.into(),
                site: f.get("name").and_then(Value::as_str).map(String::from),
                what: other.err().unwrap_or_else(|| "not a function".into()),
            }),
        })
        .collect()
}

/// A mod's table checked whole: its sites in order, then its functions, or the first fault naming `place` and the row.
pub fn parse_mod_table(text: &str, place: &str) -> Result<Vec<ModSite>, TableError> {
    let fault = |site: Option<String>, what: String| TableError { place: place.into(), site, what };
    let rows = parse_rows(text, place, true)?;
    // (the values and tables the data rules read are the core's)
    if let Ok(doc) = text.parse::<Table>()
        && let Some(k) = ["value", "table"].into_iter().find(|k| doc.contains_key(*k))
    {
        return Err(fault(None, format!("[[{k}]]: the core's (game/sites/sites.toml), never a mod's")));
    }
    let functions = written_functions(text, place)?;
    let n = rows.len() + functions.len();
    if n == 0 {
        return Err(fault(None, "no [[site]] or [[function]] rows".into()));
    }
    if n > SITES_A_MOD {
        return Err(fault(None, format!("{n} sites and functions, at most {SITES_A_MOD} a mod")));
    }
    let mut out = Vec::new();
    let mut seen = BTreeSet::new();
    for (i, r) in rows.into_iter().enumerate() {
        let t = match r {
            Row::Site(t) | Row::Reference(t) => t,
        };
        let label = t
            .get("name")
            .or_else(|| t.get("site"))
            .and_then(Value::as_str)
            .map_or_else(|| format!("#{}", i + 1), String::from);
        let s = check_mod_site(&Value::Table(t)).map_err(|e| fault(Some(label.clone()), e))?;
        if !seen.insert(s.name().to_string()) {
            return Err(fault(Some(label), "its name is taken".into()));
        }
        out.push(s);
    }
    for (i, f) in functions.into_iter().enumerate() {
        let label = f.get("name").and_then(Value::as_str).map_or_else(|| format!("function #{}", i + 1), String::from);
        let s = check_mod_function(&f).map_err(|e| fault(Some(label.clone()), e))?;
        if !seen.insert(s.name().to_string()) {
            return Err(fault(Some(label), "its name is taken".into()));
        }
        out.push(s);
    }
    Ok(out)
}

/// The permissions a mod's whole table needs at the build: for its sites the highest of their tiers
/// ([`ModSite::tier`]), and `hooks.call` for a function.
pub fn table_permissions(rows: &[ModSite]) -> Vec<&'static str> {
    let mut out = Vec::new();
    if rows.iter().any(|r| matches!(r, ModSite::Own { .. })) {
        out.push("hooks.unsafe");
    } else if rows.iter().any(|r| matches!(r, ModSite::Engine { .. })) {
        out.push("hooks.observe");
    }
    if rows.iter().any(|r| matches!(r, ModSite::Function { .. })) {
        out.push(HOOKS_CALL);
    }
    out
}

/// One line of the list: a site's row, or a whole mod's (`site` `None`: `*`, its note why it was left out).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ListRow {
    /// The mod's id.
    pub id: String,
    /// Its code's hash.
    pub hash: String,
    /// The site's row; `None` for the whole mod.
    pub site: Option<SiteRow>,
    /// Why it was not built (empty: it was).
    pub note: String,
}

/// What the list says of one site.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SiteRow {
    /// Its name in the mod's calls.
    pub name: String,
    /// Its slot, when built as a site of the mod's own.
    pub slot: Option<usize>,
    /// Where it is reached.
    pub thread: Thread,
    /// What its listener is.
    pub shape: Shape,
    /// Its form.
    pub at: Form,
    /// An entry that may return.
    pub can_return: bool,
    /// A data rule's template.
    pub rule: Option<Rule>,
    /// Its arguments.
    pub args: Vec<Arg>,
    /// The game's site a built row hooks by name.
    pub engine: Option<String>,
    /// A function to call, not a site: its line says where it is and what it gives back, and the site's keys above
    /// are not written.
    pub function: Option<FunctionRow>,
}

/// What the list says of one function to call, beside its name and arguments.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FunctionRow {
    /// Its address in this build, when found.
    pub address: Option<u64>,
    /// The registers its results come back in.
    pub returns: Vec<Arg>,
}

fn clean(s: &str) -> String {
    s.replace(['\t', '\r', '\n'], " ")
}

impl ListRow {
    /// Its line (tab-separated: 12 fields for a site, 8 for a function).
    pub fn line(&self) -> String {
        let mut f: Vec<String> = vec![self.id.clone(), self.hash.clone()];
        let list = |a: &[Arg]| {
            let a: Vec<String> = a.iter().map(ToString::to_string).collect();
            if a.is_empty() { "-".to_string() } else { a.join(",") }
        };
        if let Some(s) = &self.site
            && let Some(c) = &s.function
        {
            let at = c.address.filter(|_| self.note.is_empty()).map_or_else(|| "-".into(), |a| format!("f_{a:08x}"));
            f.extend([s.name.clone(), "call".into(), at, list(&s.args), list(&c.returns), clean(&self.note)]);
            return f.join("\t");
        }
        match &self.site {
            None => {
                f.push("*".into());
                f.extend(std::iter::repeat_n("-".to_string(), 8));
            }
            Some(s) => {
                f.push(s.name.clone());
                f.push(s.slot.map_or_else(|| "-".into(), |k| k.to_string()));
                f.push(if s.thread == Thread::Serial { "serial" } else { "worker" }.into());
                f.push(
                    match s.shape {
                        Shape::Event => "event",
                        Shape::Filter => "filter",
                        Shape::Data => "data",
                    }
                    .into(),
                );
                f.push(s.at.name().into());
                f.push(if s.can_return { "1" } else { "0" }.into());
                f.push(s.rule.map_or("-", Rule::name).into());
                f.push(list(&s.args));
                f.push(s.engine.clone().filter(|_| self.note.is_empty()).unwrap_or_else(|| "-".into()));
            }
        }
        f.push(clean(&self.note));
        f.join("\t")
    }
}

/// The list's text: the header, then a line per row whose id and hash fit a line.
pub fn list_text(rows: &[ListRow]) -> String {
    let mut out = format!("# {LIST_NAME} {LIST_FORMAT}: {LIST_HEADER}\n");
    for r in rows.iter().filter(|r| mod_id_valid(&r.id) && !r.hash.contains(['\t', '\r', '\n'])) {
        out.push_str(&r.line());
        out.push('\n');
    }
    out
}

/// What placing the mods' sites gave.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ModPlacement {
    /// The placed hooks, a slot each (several mods' sites at one point share one), after the game's own.
    pub sites: Vec<Placed>,
    /// The list's rows: each site of each mod, or a whole mod's line.
    pub rows: Vec<ListRow>,
    /// A line per mod: taken, or why not.
    pub log: Vec<String>,
}

impl ModPlacement {
    /// The game folder's `mod_sites.txt`.
    pub fn list(&self) -> String {
        list_text(&self.rows)
    }
}

/// What the mods' sites must not meet: the game's own placement and the functions the host wraps.
#[derive(Clone, Copy, Debug)]
pub struct Around<'a> {
    /// The game's own sites as placed (`apply`'s).
    pub placed: Option<&'a [Placed]>,
    /// The game's own sites, read for this build (a row naming one by name takes its definition).
    pub sites: &'a [Site],
    /// Functions the host runs under a wrapper of its own (a `return` site cannot go there).
    pub wrapped: &'a BTreeSet<u64>,
}

/// Where a hook goes, for two sites to share one: its function, form, offset and `can_return`.
type PointKey = (u64, &'static str, u64, bool);

fn point_key(p: &Placed) -> PointKey {
    let (form, pc, cr) = match p.point {
        Point::Entry { can_return } => ("entry", 0, can_return),
        Point::Return => ("return", 0, false),
        Point::Wrap => ("wrap", 0, false),
        Point::After { pc } => ("after", pc, false),
        Point::Before { pc } => ("before", pc, false),
        Point::Branch { pc } => ("branch", pc, false),
        Point::Allow { pc } => ("allow", pc, false),
        Point::Replace { pc, .. } => ("replace", pc, false),
        Point::Jump { pc, .. } => ("jump", pc, false),
    };
    (p.entry, form, pc, cr)
}

/// A shared slot: its number, its thread, and its registers (by bank: x3 and w3 are one, s1 and d1 are one) with how
/// each is read.
#[derive(Clone, Debug)]
struct Shared {
    slot: usize,
    thread: Thread,
    regs: BTreeMap<(bool, u8), (RegClass, table::ArgType)>,
}

fn bank(a: &Arg) -> (bool, u8) {
    (matches!(a.class, RegClass::X | RegClass::W), a.reg)
}

/// `p`'s registers with `args` added, or `None` when they cannot share it: another thread, a register read as another
/// type, more than [`MOD_ARGS`] together.
fn shares(p: &Shared, thread: Thread, args: &[Arg]) -> Option<BTreeMap<(bool, u8), (RegClass, table::ArgType)>> {
    if p.thread != thread {
        return None;
    }
    let mut regs = p.regs.clone();
    for a in args {
        if *regs.entry(bank(a)).or_insert((a.class, a.ty)) != (a.class, a.ty) {
            return None;
        }
    }
    (regs.len() <= MOD_ARGS).then_some(regs)
}

/// The pcs the game's own sites (and the mods' taken so far) hold at their branches, the instructions replaced, and
/// the jumps.
#[derive(Default)]
struct Taken {
    branches: BTreeSet<u64>,
    replaced: BTreeSet<u64>,
    jumps: BTreeSet<u64>,
}

impl Taken {
    fn add(&mut self, p: &Placed) {
        match p.point {
            Point::Branch { pc } | Point::Allow { pc } => {
                self.branches.insert(pc);
            }
            Point::Replace { pc, .. } => {
                self.replaced.insert(pc);
            }
            Point::Jump { pc, .. } => {
                self.jumps.insert(pc);
            }
            _ => {}
        }
    }

    /// Why `p` cannot go where it is beside what is taken.
    fn clash(&self, p: &Placed) -> Option<String> {
        match p.point {
            Point::Branch { pc } | Point::Allow { pc } if self.branches.contains(&pc) => {
                Some(format!("{pc:#x} has a branch or allow site of the game's or another mod's: one per branch"))
            }
            Point::After { pc } if self.replaced.contains(&pc) => {
                Some(format!("{pc:#x} is replaced by one of the game's sites: no code after it"))
            }
            Point::Before { pc } if self.jumps.contains(&pc) => {
                Some(format!("{pc:#x} has a jump site of the game's: one site before an instruction"))
            }
            _ => None,
        }
    }
}

/// One mod's own site, found in `space`: the address its signature's first word is at (its function's entry, with
/// none) and its function's entry, or why not. `located`: its entry for the build gave its function, which is then
/// where it is, its signature (when it has one) checked there; else its signature finds it exactly once. Its guards
/// hold either way.
pub fn find_one(s: &Site, located: bool, space: &Space<'_>) -> Result<(u64, u64), String> {
    let c = s.code().ok_or("not code")?;
    let at = if located {
        let at = c.function.wrapping_add_signed(c.signature_offset);
        if let Some(sig) = &c.signature
            && !space.index(at).is_some_and(|i| sig.matches_at(&space.code, i))
        {
            return Err(format!(
                "its builds entry for this game build names f_{:08x}, where its signature is not (at +{:#x})",
                c.function, c.signature_offset
            ));
        }
        at
    } else {
        let sig = c.signature.as_ref().ok_or("no builds entry for this game build, and no signature")?;
        match sig.find(&space.code, space.base, 8)[..] {
            [hit] => hit,
            [] => return Err("not found in this game's code".into()),
            ref hits => {
                return Err(format!(
                    "found {}{} times in this game's code, and no builds entry names this build's",
                    if hits.len() >= 8 { "at least " } else { "" },
                    hits.len()
                ));
            }
        }
    };
    let entry = at.wrapping_add_signed(-c.signature_offset);
    let differs = c
        .guards
        .iter()
        .find(|g| !space.index(entry.wrapping_add(g.offset)).is_some_and(|i| g.signature.matches_at(&space.code, i)));
    if let Some(g) = differs {
        return Err(format!("found at {at:#x}, but its guard at +{:#x} of the function differs", g.offset));
    }
    Ok((at, entry))
}

/// The game's site a row names, as a mod's listener may take it: (thread, shape, form, `can_return`, args), or why not.
fn engine_target(target: &str, sites: &[Site], placed: Option<&[Placed]>) -> Result<Target, String> {
    let s = sites
        .iter()
        .find(|s| s.name == target)
        .filter(|_| placed.is_some_and(|p| p.iter().any(|p| p.name == target)))
        .ok_or_else(|| format!("the game's site {target} is not in this game build's table"))?;
    let c = s.code().ok_or_else(|| format!("the game's site {target} is not one in the code"))?;
    if c.rule.is_some() {
        return Err(format!(
            "the game's site {target} is a data rule (its C reads a value): it has no callback to chain"
        ));
    }
    if s.decides_on_worker() {
        return Err(format!(
            "the game's site {target} changes the game's outcome on a worker thread: only the game's own callback \
             answers there"
        ));
    }
    if s.args.len() > MOD_ARGS || s.args.iter().any(|a| a.name.is_none()) {
        return Err(format!("the game's site {target} has arguments a mod's listener cannot be given"));
    }
    let shape = if s.thread == Thread::Serial && s.shape == Shape::Filter && c.form != Form::Replace {
        Shape::Filter
    } else {
        Shape::Event
    };
    Ok((s.thread, shape, c.form, c.can_return, s.args.clone()))
}

/// One mod placed: its new hooks, each row's slot, the shared points with its own added, the next free slot.
struct Mine {
    new: Vec<Placed>,
    /// What the sites that share a slot read besides what that slot's hook was placed with.
    more: Vec<(usize, Vec<Arg>)>,
    slots: Vec<Option<usize>>,
    /// Each row's site as the build has it (its registers the build's), `None` for a row naming a game's site.
    built: Vec<Option<Site>>,
    points: BTreeMap<PointKey, Shared>,
    next: usize,
}

/// Where the mods placed so far left things: the places taken, the shared points, the next free slot.
struct Before<'a> {
    taken: &'a Taken,
    points: &'a BTreeMap<PointKey, Shared>,
    next: usize,
}

/// One mod's sites placed, whole, or the first reason one cannot be.
fn place_one(
    sites: &[ModSite],
    lift: &Lift<'_>,
    plan: &Plan,
    space: &Space<'_>,
    build_id: &str,
    around: &Around<'_>,
    before: &Before<'_>,
) -> Result<Mine, String> {
    let mut mine = Mine {
        new: Vec::new(),
        more: Vec::new(),
        slots: Vec::new(),
        built: Vec::new(),
        points: before.points.clone(),
        next: before.next,
    };
    let mut host = HostList::default();
    let mut taken_here = Taken::default();
    for s in sites {
        if matches!(s, ModSite::Engine { .. }) {
            mine.slots.push(None);
            mine.built.push(None);
            continue;
        }
        let (site, located) = s.in_build(build_id).map_err(|e| format!("{}: {e}", s.name()))?;
        let site = &site;
        let (at, entry) = find_one(site, located, space).map_err(|e| format!("{}: {e}", site.name))?;
        if matches!(s, ModSite::Function { .. }) {
            // (a call goes to a function's entry: one the lift made a function of, and not an import's stub)
            if !plan.functions.contains_key(&entry) || plan.plt.contains_key(&entry) {
                return Err(format!("{}: {entry:#x} is not the entry of a function of the game's", site.name));
            }
            let mut found = site.clone();
            if let Kind::Code(c) = &mut found.kind {
                c.function = entry;
            }
            mine.slots.push(None);
            mine.built.push(Some(found));
            continue;
        }
        mine.built.push(Some(site.clone()));
        // (placed as the site of the next slot; one at a point it may share keeps that point's slot instead)
        let k = mine.next;
        let mut s = site.clone();
        s.name = format!("modsite.s{k}");
        if let Kind::Code(c) = &mut s.kind {
            c.function = entry;
            if let Some(r) = &mut c.rule {
                r.value = s.name.clone();
                host.values.insert(
                    r.value.clone(),
                    HostValue {
                        ident: table::ident(&s.name),
                        ctype: r.rule.host_type().into(),
                        symbol: format!("hos_modsite_value_{k}"),
                    },
                );
            }
        }
        let mut found = Found::new();
        found.insert(s.name.clone(), Location { addr: at, how: None, offset: None });
        let placed = place(std::slice::from_ref(&s), lift, &found, &host).map_err(|e| {
            let text = e.to_string();
            let why: Vec<&str> = text.lines().skip(1).map(str::trim).collect();
            format!("{}: {}", site.name, why.join("; ").replace(&format!("{}: ", s.name), ""))
        })?;
        let Some(p) = placed.sites.into_iter().next() else { return Err(format!("{}: not placed", site.name)) };
        let rule = site.code().is_some_and(|c| c.rule.is_some());
        let key = point_key(&p);
        if !rule
            && let Some(sh) = mine.points.get(&key)
            && let Some(regs) = shares(sh, site.thread, &site.args)
        {
            // (one slot, one hook: the game calls each row's listeners in turn)
            let slot = sh.slot;
            let more = site.args.iter().filter(|a| !sh.regs.contains_key(&bank(a))).cloned().collect();
            mine.more.push((slot, more));
            mine.points.insert(key, Shared { slot, thread: site.thread, regs });
            mine.slots.push(Some(slot));
            continue;
        }
        if let Some(why) = before.taken.clash(&p).or_else(|| taken_here.clash(&p)) {
            return Err(format!("{}: {why}", site.name));
        }
        if p.point == Point::Return && around.wrapped.contains(&p.entry) {
            return Err(format!(
                "{}: f_{:08x} runs under a wrapper of the host's: a return site cannot go there",
                site.name, p.entry
            ));
        }
        if p.functions().iter().any(|h| plan.plt.contains_key(h)) {
            return Err(format!("{}: in a PLT stub, whose code is not lifted", site.name));
        }
        if k >= SLOTS {
            return Err(format!(
                "the game has room for {SLOTS} mod sites, and the mods above it in the list took them"
            ));
        }
        mine.next += 1;
        if !rule {
            let regs = site.args.iter().map(|a| (bank(a), (a.class, a.ty))).collect();
            mine.points.insert(key, Shared { slot: k, thread: site.thread, regs });
        }
        taken_here.add(&p);
        mine.slots.push(Some(k));
        mine.new.push(p);
    }
    Ok(mine)
}

/// The taken mods' sites placed, each mod whole or not at all, after the game's own (`around`); `build_id`: main's.
/// A mod that does not place is listed with why; the lift goes on.
pub fn place_mods(mods: &[ModTable], image: &Image, plan: &Plan, around: &Around<'_>) -> ModPlacement {
    let mut out = ModPlacement::default();
    let build_id: String =
        image.module("main").map(|m| m.build_id.to_ascii_lowercase().chars().take(40).collect()).unwrap_or_default();
    let Some(space) = Space::of(image, "main") else {
        for m in mods {
            out.rows.push(ListRow {
                id: m.id.clone(),
                hash: m.hash.clone(),
                site: None,
                note: "the image has no main with code".into(),
            });
        }
        return out;
    };
    let lift = Lift::new(image, plan);
    let mut taken = Taken::default();
    for p in around.placed.unwrap_or_default() {
        taken.add(p);
    }
    let mut points: BTreeMap<PointKey, Shared> = BTreeMap::new();
    let mut next = 0;
    for m in mods {
        let sites = match parse_mod_table(&m.text, &format!("{}'s {TABLE}", m.id)) {
            Ok(s) => s,
            Err(e) => {
                out.log.push(format!("mod sites: {}: left out: {e}", m.id));
                out.rows.push(ListRow { id: m.id.clone(), hash: m.hash.clone(), site: None, note: e.to_string() });
                continue;
            }
        };
        let engine: Result<Vec<Option<Target>>, String> = sites
            .iter()
            .map(|s| match s {
                ModSite::Engine { name, target } => {
                    engine_target(target, around.sites, around.placed).map(Some).map_err(|e| format!("{name}: {e}"))
                }
                ModSite::Own { .. } | ModSite::Function { .. } => Ok(None),
            })
            .collect();
        let before = Before { taken: &taken, points: &points, next };
        let placed = engine.and_then(|engine| {
            place_one(&sites, &lift, plan, &space, &build_id, around, &before).map(|mine| (engine, mine))
        });
        let (engine, mine, why) = match placed {
            Ok((e, mine)) => (e, Some(mine), String::new()),
            Err(why) => (vec![None; sites.len()], None, why),
        };
        out.log.push(match &mine {
            Some(mine) => {
                let calls = sites.iter().filter(|s| matches!(s, ModSite::Function { .. })).count();
                let mut line = format!(
                    "mod sites: {}: {} site(s) placed, {} new hook(s)",
                    m.id,
                    sites.len() - calls,
                    mine.new.len()
                );
                if calls > 0 {
                    line.push_str(&format!(", {calls} function(s) to call found"));
                }
                line
            }
            None => format!("mod sites: {}: not available for this game version: {why}", m.id),
        });
        for (i, s) in sites.iter().enumerate() {
            let slot = mine.as_ref().and_then(|m| m.slots.get(i).copied().flatten());
            let built = mine.as_ref().and_then(|m| m.built.get(i).cloned().flatten());
            out.rows.push(ListRow {
                id: m.id.clone(),
                hash: m.hash.clone(),
                site: Some(site_row(s, slot, built.as_ref(), engine.get(i).cloned().flatten())),
                note: why.clone(),
            });
        }
        if let Some(mine) = mine {
            for p in &mine.new {
                taken.add(p);
            }
            points = mine.points;
            next = mine.next;
            out.sites.extend(mine.new);
            // (the hook reads what every listener of its slot does: a caller stores for it what its hook reads)
            for (slot, more) in mine.more {
                let name = format!("modsite.s{slot}");
                let hook = out.sites.iter_mut().find(|p| p.name == name).expect("a shared slot has its hook");
                hook.args.extend(more);
            }
        }
    }
    out
}

/// What the build's table says of a game's site a row names: thread, shape, form, `can_return`, arguments.
type Target = (Thread, Shape, Form, bool, Vec<Arg>);

/// A row's line in the list: a site of the mod's own as the build has it (`built`, its registers the build's), else as
/// its row has it.
fn site_row(s: &ModSite, slot: Option<usize>, built: Option<&Site>, engine: Option<Target>) -> SiteRow {
    match s {
        ModSite::Own { site, .. } => {
            let site = built.unwrap_or(site);
            let c = site.code();
            SiteRow {
                name: site.name.clone(),
                slot,
                thread: site.thread,
                shape: site.shape,
                at: c.map_or(Form::Entry, |c| c.form),
                can_return: c.is_some_and(|c| c.can_return),
                rule: c.and_then(|c| c.rule.as_ref().map(|r| r.rule)),
                args: site.args.clone(),
                engine: None,
                function: None,
            }
        }
        ModSite::Function { site, returns, .. } => {
            let address = built.and_then(Site::code).map(|c| c.function);
            let site = built.unwrap_or(site);
            SiteRow {
                name: site.name.clone(),
                slot: None,
                thread: Thread::Serial,
                shape: Shape::Event,
                at: Form::Entry,
                can_return: false,
                rule: None,
                args: site.args.clone(),
                engine: None,
                function: Some(FunctionRow { address, returns: returns.clone() }),
            }
        }
        ModSite::Engine { name, target } => {
            let (thread, shape, at, can_return, args) =
                engine.unwrap_or((Thread::Worker, Shape::Event, Form::Entry, false, Vec::new()));
            SiteRow {
                name: name.clone(),
                slot: None,
                thread,
                shape,
                at,
                can_return,
                rule: None,
                args,
                engine: Some(target.clone()),
                function: None,
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn row(text: &str) -> Result<ModSite, String> {
        check_mod_site(&Value::Table(text.parse::<Table>().unwrap()))
    }

    const OWN: &str = "name = \"step\"\ndoc = \"a step\"\nat = \"entry\"\nshape = \"event\"\nthread = \"worker\"\n\
                       signature = \"d503201f\"\nargs = [\"x0:ptr:anim\"]\n";

    #[test]
    fn a_mods_row_keeps_the_mods_rules() {
        assert!(matches!(row(OWN), Ok(ModSite::Own { .. })));
        let with = |extra: &str| row(&format!("{OWN}{extra}"));
        assert!(with("function = \"f_80000000\"\n").unwrap_err().starts_with("function is where"));
        assert!(with("require = false\n").unwrap_err().starts_with("require:"));
        assert!(with("within = \"a.b\"\n").unwrap_err().starts_with("within:"));
        assert!(with("engine = \"hos_site_x\"\n").unwrap_err().starts_with("engine:"), "an engine site is the game's");
        assert!(with("can_return = true\n").unwrap_err().contains("cannot answer"), "a worker site never answers");
        let filter = OWN.replace("shape = \"event\"", "shape = \"filter\"");
        assert!(row(&filter).is_err(), "a filter is serial");
        let replace = OWN.replace("at = \"entry\"", "at = \"replace\"\noffset = 4");
        assert!(row(&replace).unwrap_err().contains("the engine's"));
        let unnamed = OWN.replace("x0:ptr:anim", "x0:ptr");
        assert!(row(&unnamed).unwrap_err().contains("named"));
        // (a build's entry: where the site is there, its arguments perhaps in other registers)
        let build = "a".repeat(40);
        let listed = format!("{OWN}builds.{} = {{ fn = \"f_80001000\", args = [\"x1:ptr:anim\"] }}\n", &build[..8]);
        let Ok(s @ ModSite::Own { .. }) = row(&listed) else { panic!("an entry is read") };
        let (site, located) = s.in_build(&build).unwrap();
        assert!(located && site.code().unwrap().function == 0x8000_1000 && site.args[0].reg == 1, "{site:?}");
        let (site, located) = s.in_build(&"b".repeat(40)).unwrap();
        assert!(
            !located && site.code().unwrap().function == 0 && site.args[0].reg == 0,
            "another build: its signature"
        );
        assert!(
            with("builds.aaaaaaaa = { fn = \"f_80001000\", point = { call = \"f_1\" } }\n")
                .unwrap_err()
                .contains("a mod's entry")
        );
        assert!(with("builds.aaaaaaaa = \"f_80001000\"\n").unwrap_err().contains("a build's entry is a table"));
        assert!(with("builds.abc = { fn = \"f_80001000\" }\n").is_err(), "a build key is 8 digits or more");
        let alone = OWN.replace("signature = \"d503201f\"\n", "");
        assert!(row(&alone).unwrap_err().contains("found by its signature"), "neither a signature nor an entry");
        let rule = "name = \"k\"\ndoc = \"d\"\nat = \"after\"\noffset = 0\nshape = \"data\"\nthread = \"worker\"\n\
                    signature = \"d503201f\"\nrule = \"scale_f32\"\nargs = [\"s0:f32:out\"]\n";
        assert!(matches!(row(rule), Ok(ModSite::Own { .. })), "a mod's rule over its slot's value");
        assert!(matches!(
            row("site = \"items.pouchAdd\"\nname = \"pouch\"\n"),
            Ok(ModSite::Engine { name, target }) if name == "pouch" && target == "items.pouchAdd"
        ));
        assert!(row("site = \"items.pouchAdd\"\nat = \"entry\"\n").unwrap_err().contains("holds only"));
    }

    #[test]
    fn a_function_to_call_is_read_and_listed() {
        const F: &str = "format = 1\n[[function]]\nname = \"count\"\ndoc = \"d\"\nsignature = \"d503201f\"\n\
                         args = [\"x0:ptr:it\", \"s0:f32:scale\"]\nreturns = [\"w0:i32:n\", \"s0:f32:x\"]\n";
        let rows = parse_mod_table(F, "t").unwrap();
        assert!(matches!(&rows[..], [ModSite::Function { returns, .. }] if returns.len() == 2), "{rows:?}");
        assert_eq!(table_permissions(&rows), ["hooks.call"], "a function alone asks for no hooks tier");
        let with_site = format!("{F}[[site]]\n{OWN}");
        assert_eq!(table_permissions(&parse_mod_table(&with_site, "t").unwrap()), ["hooks.unsafe", "hooks.call"]);
        let bad = |from: &str, to: &str| parse_mod_table(&F.replace(from, to), "t").unwrap_err().to_string();
        assert!(bad("x0:ptr:it", "x9:ptr:it").contains("never on the stack"));
        assert!(bad("s0:f32:scale", "s8:f32:scale").contains("never on the stack"));
        assert!(bad("\"s0:f32:scale\"", "\"w0:u32:other\"").contains("two arguments in one register"));
        assert!(bad("w0:i32:n", "w1:i32:n").contains("a result is in x0"));
        assert!(bad("w0:i32:n", "w0:i32:it").contains("has that name"));
        assert!(bad("doc = \"d\"", "doc = \"d\"\nat = \"entry\"").contains("a function holds"));
        assert!(bad("signature = \"d503201f\"\n", "").contains("found by its signature"));
        let moved =
            format!("{F}builds.aaaaaaaa = {{ fn = \"f_80001000\", args = [\"x9:ptr:it\", \"s0:f32:scale\"] }}\n");
        assert!(parse_mod_table(&moved, "t").unwrap_err().to_string().contains("in build aaaaaaaa"));
        assert!(crate::parse_definitions(F, "t").unwrap_err().to_string().contains("[[function]]"), "a player's only");
        let line = |address, note: &str| {
            let mut s = site_row(&rows[0], None, None, None);
            s.function.as_mut().unwrap().address = address;
            ListRow { id: "a/b".into(), hash: "h".into(), site: Some(s), note: note.into() }.line()
        };
        assert_eq!(
            line(Some(0x8001_2340), ""),
            "a/b\th\tcount\tcall\tf_80012340\tx0:ptr:it,s0:f32:scale\tw0:i32:n,s0:f32:x\t"
        );
        assert!(line(Some(0x8001_2340), "left out").contains("\tcall\t-\t"), "no address for a mod left out");
    }

    #[test]
    fn a_function_takes_a_register_each_and_names_the_game_reads() {
        let function = |name: &str, args: &[String], more: &str| {
            let args: Vec<String> = args.iter().map(|a| format!("\"{a}\"")).collect();
            parse_mod_table(
                &format!(
                    "format = 1\n[[function]]\nname = \"{name}\"\ndoc = \"d\"\nsignature = \"d503201f\"\n\
                     args = [{}]\n{more}",
                    args.join(", ")
                ),
                "t",
            )
            .map_err(|e| e.to_string())
        };
        // (every register a call sets: more than a hook reads)
        let mut all: Vec<String> = (0..9).map(|n| format!("x{n}:ptr:i{n}")).collect();
        all.extend((0..8).map(|n| format!("s{n}:f32:f{n}")));
        let rows = function("all", &all, "").unwrap();
        assert_eq!(rows[0].in_build(&"a".repeat(40)).unwrap().0.args.len(), 17);
        let nine: Vec<String> = (0..9).map(|n| format!("x{n}:ptr:i{n}")).collect();
        let hook =
            OWN.replace("\"x0:ptr:anim\"", &nine.iter().map(|a| format!("\"{a}\"")).collect::<Vec<_>>().join(", "));
        assert!(row(&hook).unwrap_err().contains("at most 8 arguments"), "a hook's cap stays");
        // (a result's name against every build's arguments, whichever is read first: with no args of the row's, each
        // build names its own)
        let clash = "format = 1\n[[function]]\nname = \"f\"\ndoc = \"d\"\nreturns = [\"w0:i32:out\"]\n\
                     builds.aaaaaaaa = { fn = \"f_80001000\", signature = \"d503201f\", args = [\"x0:ptr:it\"] }\n\
                     builds.bbbbbbbb = { fn = \"f_80002000\", signature = \"d503201f\", args = [\"x0:ptr:out\"] }\n";
        let e = parse_mod_table(clash, "t").unwrap_err().to_string();
        assert!(e.contains("in build bbbbbbbb") && e.contains("has that name"), "{e}");
        // (as long as the game reads, and no longer)
        let long = |n: usize| "a".repeat(n);
        assert!(function(&long(63), &[format!("x0:ptr:{}", long(31))], "").is_ok());
        assert!(function(&long(64), &[], "").unwrap_err().contains("at most 63"));
        assert!(function("f", &[format!("x0:ptr:{}", long(32))], "").unwrap_err().contains("at most 31"));
        let returns = format!("returns = [\"w0:i32:{}\"]\n", long(32));
        assert!(function("f", &[], &returns).unwrap_err().contains("at most 31"));
    }

    #[test]
    fn a_table_is_checked_whole() {
        let t = format!("format = 1\n[[site]]\n{OWN}\n[[site]]\nsite = \"a.b\"\n");
        assert_eq!(parse_mod_table(&t, "t").unwrap().len(), 2);
        let twice = format!("format = 1\n[[site]]\n{OWN}\n[[site]]\n{OWN}");
        assert!(parse_mod_table(&twice, "t").unwrap_err().to_string().contains("defined twice"));
        let other = format!("format = 2\n[[site]]\n{OWN}");
        assert!(parse_mod_table(&other, "t").unwrap_err().to_string().contains("format = 1 expected"), "one format");
        assert!(parse_mod_table("format = 1\n", "t").is_err(), "no rows");
        for k in ["value", "table"] {
            let own = format!("format = 1\n[[site]]\n{OWN}\n[[{k}]]\nname = \"a.b\"\nsymbol = \"s\"\n");
            assert!(parse_mod_table(&own, "t").unwrap_err().to_string().contains("the core's"), "{k}");
        }
        let many =
            format!("format = 1\n{}", (0..33).map(|i| format!("[[site]]\nsite = \"a.s{i}\"\n")).collect::<String>());
        assert!(parse_mod_table(&many, "t").unwrap_err().to_string().contains("at most 32"));
    }

    #[test]
    fn ids_that_would_break_a_line_are_not_listed() {
        assert!(mod_id_valid("a-b/c.d_e1"));
        for bad in ["a", "a/b/c", "A/b", "a/b\tc", "a/-b", "a/b--c", "/b", &format!("a/{}", "b".repeat(65))] {
            assert!(!mod_id_valid(bad), "{bad}");
        }
        let rows = [
            ListRow { id: "a/b".into(), hash: "sha256:1".into(), site: None, note: "left\tout".into() },
            ListRow { id: "a/b\nx".into(), hash: "h".into(), site: None, note: String::new() },
        ];
        let text = list_text(&rows);
        assert_eq!(text.lines().count(), 2, "{text}");
        assert!(text.starts_with("# mod_sites.txt 2:"));
        assert_eq!(text.lines().nth(1).unwrap(), "a/b\tsha256:1\t*\t-\t-\t-\t-\t-\t-\t-\t-\tleft out");
    }
}
