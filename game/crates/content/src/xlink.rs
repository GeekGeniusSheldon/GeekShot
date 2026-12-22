//! Sound links (xlink2): the game's database of what each sound set plays for each trigger
//! (`SLink2/slink2.Product.<n>.bslnk.zs`), and the sound-set fallback the `"links"` patches make in the player's copy
//! of it ([`apply`]). Nothing of the game's file is in a mod or in Longshot: the merge reads the player's own file at the
//! start. docs/modding/files.md "Sound sets" has the patch format for authors; [`crate::patch`] reads the patch file.
//!
//! **The format** (little-endian, 64-bit offsets; the sound database's versions 0x21 and 0x22, the layout
//! dt-12345/xlink2 (GPLv3) and shadowninja108/WoomLink describe; this game's is 0x22). A header of 0x60 bytes: `"XLNK"`,
//! the data's size, the version, counts, the positions of the shared tables, the user count (0x48), and last the
//! positions of the condition table (0x50) and of the name table (0x58). Then the users' name hashes (each the CRC-32 of
//! a sound set's name, sorted), aligned to 8 their offsets, and the parameter definitions (the user parameters' count at
//! +4). Then the shared tables (asset parameters, trigger parameters, local property names, values, randoms, curves),
//! the users one after another, the condition table and the name table, the file's end. A name is an offset into the
//! name table; a condition an offset into the condition table; an asset's parameters an offset into the asset
//! parameter table; a property or enum value an index into the shared lists: none of those names a user. So is the
//! property a switch or blend-by container watches (its `propertyIndex`, at +0x1c): an index into the file's local
//! property name table (header +0x20), not into the user's own list (all 968 such containers of the game's file name
//! the same property there as their name says), so a merged user's containers keep theirs. The header's shared tables
//! (+0x18, +0x20, +0x40) must lie before the users: a file laid out otherwise is refused, not written.
//!
//! **A user** (a sound set, what an actor's SLink component names as its `UserName`): a header of 0x38 bytes (a word the
//! game sets as it loads it, the local property count as a u16, a u16 the references leave unnamed (0 to 3 in the game's
//! file: a merged user keeps its own), then the counts of asset calls, assets, random
//! containers, action slots, actions, action triggers, properties, property triggers and always triggers, a pad, and the
//! offset of its trigger table from its start). Then its local properties' names, its user parameters (4 bytes each),
//! the asset calls' indices sorted by their key's bytes (u16 each, aligned to 4), the asset calls (0x30 each: key, asset
//! index (-1 for a container), flags (bit 0 a container), emit count, parent's index (-1 at the top), GUID, the key's
//! CRC-32, parameters (a container's: its offset among the containers), condition), the containers (a type byte, a
//! blend-by byte, then its children's first and last call indices; a switch or blend-by 0x20 bytes, the others 0x10),
//! and at the trigger table: action slots (0x10: name, first and last action), actions (0x10: name, first trigger
//! (i16), a prefix byte, last trigger (i32)), action triggers (0x28: its call at +8, an offset from the first call),
//! properties (0x18: name, global, first and last trigger), property triggers (0x20, call at +8) and always triggers
//! (0x18, call at +8).
//!
//! **The fallback** ([`fallback`]). The game finds an asset call by its key among the user's own, and an action by its
//! slot's and its own names. A user given another's sounds with its own as the fallback is written as a new user: every
//! asset call of the set it uses, then each of its own top-level calls whose key that set has no top-level call of
//! (with its children and every call of a kept container's range; and a call its own trigger plays straight out of a
//! container that set's call replaced, whose key that set lacks), the containers of both, the action slots and actions
//! of that set, then its own actions (and slots) that are written, their triggers pointing at the call of the same key
//! (that set's when it has one, its own when not), its own properties that set lacks, and that set's always triggers,
//! then its own, likewise pointed (one whose key that set plays always itself is dropped: that set's own always
//! triggers say when that key plays). Which of its own actions are written is the op's choice ([`OwnSounds`]): by
//! "moves" (the default) one whose name that set has in no slot (the game fires one moment of the actor under several
//! slots, which two sets name differently), and in it, where a trigger plays a key that set has, only such triggers, so
//! that set's sound and its own never play for one moment; by "all" one that set lacks by slot and name; by "none"
//! none, nor its properties, always triggers or other top-level calls. Then the triggers of the op's `keep` names (into
//! that set's action or property of the name where it has one), never those or the calls of its `drop` names. A
//! top-level call of its own a `map` entry takes (the first; not dropped, of a key that set lacks) is written as a copy
//! of that set's call the entry names, under its own key, with copies of a container's children after it (each
//! container's range its own run), its triggers pointing there: the game's code asking for its own key plays that set's
//! sound. The op's `skip` names that set's sounds no trigger plays: its own triggers of such a call are not written,
//! nor one of its own that would play it (the call stays, for the game's code asking for it by key). An action or
//! property left with no trigger, or a slot with no action, is not written: the game's file has none. By the op's
//! `voices: "theirs"` a voice line of its own (an asset whose sound group, its `GroupName`
//! parameter, ends in `Voice`, or a container of only such; [`User::voiced`]) of a key that set lacks, neither kept nor
//! mapped, is not kept and none of its own triggers plays it: that set's voice lines alone play, its own effects as the
//! rule says. Its local properties are both sets' names, sorted by their bytes, as the game's
//! are; its user parameters stay its own (the sound's group, priority and limits are the actor's). The new user goes at
//! the end of the users, before the condition table, and the user's offset names it: no other user moves, and the old
//! one is left where it was. Nothing the user's calls name outside the user moves either: only the header's size and
//! the positions of the condition and name tables grow by it.
//!
//! The archives a set's sounds are in are not this file's: the game loads a user's from its line of
//! `Sound/ResourceListPack/BarslistPack.Product.<n>.byml.zs` (`BarslistTable/<user>/Bars`, with its `ChoiceAsset`), so
//! the same op applied to that file adds the other set's to the user's line (`crate::patch::apply`'s
//! `apply_sound_list`). The content stage writes both patches for a changed actor's `sounds` ([`crate::plan`]).

use crate::crc::crc32;
use crate::patch::{OpFailure, Own, OwnSounds, PatchUse, Voices, glob};
use std::collections::{BTreeMap, HashMap, HashSet};

/// The sound database's versions read here (this game's is 0x22; 0x21 has the same layout).
const VERSIONS: [u32; 2] = [0x21, 0x22];
const HEADER: usize = 0x60;
const USER_HEADER: usize = 0x38;
const CALL: usize = 0x30;
const SLOT: usize = 0x10;
const ACTION: usize = 0x10;
const ACTION_TRIGGER: usize = 0x28;
const PROPERTY: usize = 0x18;
const PROPERTY_TRIGGER: usize = 0x20;
const ALWAYS_TRIGGER: usize = 0x18;
/// Users at most: the game's database has some 1,200.
const USERS: usize = 1 << 16;

/// Whether `b`, served at `target`, is the sound links: a link database (`"XLNK"`) of the sound links' folder
/// (`SLink2/`; the effect links of `ELink2/` share the magic, not the layout of their users).
#[must_use]
pub fn is_sound_links(target: &str, b: &[u8]) -> bool {
    // (matched as the merge finds a file: any case, a backslash for `/`)
    let t = target.as_bytes();
    b.starts_with(b"XLNK") && t.len() > 6 && t[..6].eq_ignore_ascii_case(b"slink2") && matches!(t[6], b'/' | b'\\')
}

/// The `N` bytes at `at`, or why not (past the file; an offset so large it wraps is past it too).
fn bytes_at<const N: usize>(b: &[u8], at: usize) -> Result<[u8; N], String> {
    at.checked_add(N).and_then(|end| b.get(at..end)).and_then(|s| s.try_into().ok()).ok_or_else(|| cut_short(at))
}

fn u16_at(b: &[u8], at: usize) -> Result<u16, String> {
    bytes_at(b, at).map(u16::from_le_bytes)
}

fn u32_at(b: &[u8], at: usize) -> Result<u32, String> {
    bytes_at(b, at).map(u32::from_le_bytes)
}

fn u64_at(b: &[u8], at: usize) -> Result<u64, String> {
    bytes_at(b, at).map(u64::from_le_bytes)
}

fn i32_at(b: &[u8], at: usize) -> Result<i32, String> {
    u32_at(b, at).map(|v| v as i32)
}

fn cut_short(at: usize) -> String {
    format!("the sound links end before {at:#x}")
}

fn usize_of(v: u64) -> Result<usize, String> {
    usize::try_from(v).map_err(|_| "an offset past the file".to_owned())
}

fn align(v: usize, to: usize) -> usize {
    v.div_ceil(to) * to
}

/// The parameter definitions of a database ([`Db::groups`]): their size, the user, asset, custom and trigger
/// parameters' counts, aligned to 8 a 0x18-byte record each (its name an offset past the records, its type), then the
/// names; the asset parameters after them, aligned to 8. An asset's parameters are a mask of those it has, then a word
/// each.
fn groups(b: &[u8], params_at: usize, user_params: usize, first_user: usize) -> Result<(usize, Option<u32>), String> {
    let bad = || "its parameter definitions do not fit it".to_owned();
    let defs_size = u32_at(b, params_at)? as usize;
    let (asset_n, trigger_n) = (u32_at(b, params_at + 8)? as usize, u32_at(b, params_at + 16)? as usize);
    if asset_n > 64 || trigger_n > 256 {
        return Err(bad());
    }
    let defs_at = align(params_at + 20, 8);
    let def_names = defs_at + 0x18 * (user_params + asset_n + trigger_n);
    let assets_at = align(params_at + defs_size, 8);
    if assets_at > first_user || (asset_n > 0 && def_names > assets_at) {
        return Err(bad());
    }
    let mut group_bit = None;
    for i in 0..asset_n {
        let at = def_names.checked_add(usize_of(u64_at(b, defs_at + 0x18 * (user_params + i))?)?);
        let name = at.and_then(|at| b.get(at..assets_at)).and_then(|s| s.split(|&c| c == 0).next());
        if name == Some(b"GroupName") {
            group_bit = Some(i as u32);
        }
    }
    Ok((assets_at, group_bit))
}

/// The database's header, as the merge reads it.
struct Db<'a> {
    b: &'a [u8],
    size: usize,
    users: usize,
    offsets_at: usize,
    user_params: usize,
    conditions: usize,
    names: usize,
    /// The asset parameter table's start, and which of an asset's parameters is its sound group (`GroupName`, a bit of
    /// its parameter mask), when the parameter definitions name one; or why they could not be read. Only `voices:
    /// "theirs"` needs them ([`Db::voice`]): a merge without it never fails on them.
    groups: Result<(usize, Option<u32>), String>,
}

impl<'a> Db<'a> {
    fn read(b: &'a [u8]) -> Result<Db<'a>, String> {
        if b.len() < HEADER || !b.starts_with(b"XLNK") {
            return Err("not a link database (XLNK)".into());
        }
        let version = u32_at(b, 8)?;
        if !VERSIONS.contains(&version) {
            return Err(format!("a link database of version {version:#x}, not the sound links' (0x21 or 0x22)"));
        }
        let size = u32_at(b, 4)? as usize;
        let users = u32_at(b, 0x48)? as usize;
        let conditions = usize_of(u64_at(b, 0x50)?)?;
        let names = usize_of(u64_at(b, 0x58)?)?;
        if size > b.len() || users > USERS || conditions > names || names > size {
            return Err("its header does not fit it".into());
        }
        let offsets_at = align(HEADER + 4 * users, 8);
        let params_at = align(offsets_at + 8 * users, 8);
        let user_params = u32_at(b, params_at + 4)? as usize;
        if params_at + 8 > conditions || user_params > 256 {
            return Err("its header does not fit it".into());
        }
        // (the shared tables the header names besides these two lie before the users, so a new user written at the
        // condition table moves none of them: a file laid out otherwise is not one this writes)
        let mut first_user = conditions;
        for i in 0..users {
            let at = usize_of(u64_at(b, offsets_at + 8 * i)?)?;
            if at < params_at + 8 || at >= conditions {
                return Err("a set lies outside the users".into());
            }
            first_user = first_user.min(at);
        }
        for field in [0x18, 0x20, 0x40] {
            if usize_of(u64_at(b, field)?)? > first_user {
                return Err("a shared table lies after the users: a layout this does not write".into());
            }
        }
        let groups = groups(b, params_at, user_params, first_user);
        Ok(Db { b, size, users, offsets_at, user_params, conditions, names, groups })
    }

    /// Whether the asset of these parameters (an offset into the asset parameter table) is in a sound group of voices:
    /// its `GroupName` a name (a reference of type 1, into the name table) ending in `Voice`, as the game's
    /// `PlayerVoice` and `ActorVoice`.
    fn voice(&self, param: usize) -> Result<bool, String> {
        let (assets_at, bit) = self.groups.clone()?;
        let bit = bit.ok_or("its sounds have no group (GroupName) to tell a voice line by")?;
        let at = assets_at.checked_add(param).ok_or("an asset's parameters past the file")?;
        let mask = u64_at(self.b, at)?;
        if mask >> bit & 1 == 0 {
            return Ok(false);
        }
        let word = u32_at(self.b, at + 8 + 4 * (mask & ((1u64 << bit) - 1)).count_ones() as usize)?;
        Ok(word >> 24 == 1 && self.name(u64::from(word & 0xff_ffff))?.ends_with("Voice"))
    }

    /// The text at a name offset.
    fn name(&self, off: u64) -> Result<&'a str, String> {
        let at = self.names.checked_add(usize_of(off)?).filter(|&a| a < self.size).ok_or("a name past the file")?;
        let end = self.b[at..self.size].iter().position(|&c| c == 0).ok_or("a name with no end")?;
        std::str::from_utf8(&self.b[at..at + end]).map_err(|_| "a name that is no UTF-8".to_owned())
    }

    /// The index of the user of this name, by its hash.
    fn user_index(&self, name: &str) -> Option<usize> {
        let hash = crc32(name.as_bytes());
        (0..self.users).find(|&i| u32_at(self.b, HEADER + 4 * i).ok() == Some(hash))
    }

    /// The user of this name and its index among the users.
    fn user(&self, name: &str) -> Result<(usize, User<'a>), String> {
        let i = self.user_index(name).ok_or_else(|| format!("the sound links have no set {name}"))?;
        let at = usize_of(u64_at(self.b, self.offsets_at + 8 * i)?)?;
        User::read(self, at).map(|u| (i, u)).map_err(|e| format!("the set {name}: {e}"))
    }
}

/// One asset call of a user, as read.
#[derive(Clone, Copy)]
struct Call<'a> {
    raw: &'a [u8],
    key: &'a str,
    container: bool,
    parent: i32,
    /// A container's offset among the user's containers; an asset's, among the asset parameters.
    param: usize,
}

/// One action of a slot: its record and its triggers' records.
struct Action<'a> {
    raw: &'a [u8],
    name: &'a str,
    triggers: Vec<&'a [u8]>,
}

struct Slot<'a> {
    raw: &'a [u8],
    name: &'a str,
    actions: Vec<Action<'a>>,
}

struct Property<'a> {
    raw: &'a [u8],
    name: &'a str,
    triggers: Vec<&'a [u8]>,
}

/// A user read: its parts, each record kept as its bytes.
struct User<'a> {
    header: &'a [u8],
    local: Vec<(u64, &'a str)>,
    params: &'a [u8],
    calls: Vec<Call<'a>>,
    containers: &'a [u8],
    slots: Vec<Slot<'a>>,
    properties: Vec<Property<'a>>,
    always: Vec<&'a [u8]>,
}

/// The records of `count` entries of `size` bytes at `at`.
fn records(b: &[u8], at: usize, count: usize, size: usize, end: usize) -> Result<Vec<&[u8]>, String> {
    let to =
        count.checked_mul(size).and_then(|n| n.checked_add(at)).filter(|&t| t <= end).ok_or("a table past its user")?;
    Ok(b[at..to].chunks_exact(size).collect())
}

/// A trigger range (first, last): `None` when empty.
fn range(first: i64, last: i64, count: usize) -> Result<Option<(usize, usize)>, String> {
    if first < 0 || last < first {
        return Ok(None);
    }
    let (f, l) = (first as usize, last as usize);
    if l >= count {
        return Err("a range past its table".into());
    }
    Ok(Some((f, l)))
}

impl<'a> User<'a> {
    fn read(db: &Db<'a>, base: usize) -> Result<User<'a>, String> {
        let b = db.b;
        let end = db.conditions;
        if base.checked_add(USER_HEADER).is_none_or(|e| e > end) {
            return Err("its header lies past the users".into());
        }
        let header = &b[base..base + USER_HEADER];
        let local_count = u16_at(b, base + 4)? as usize;
        let n = |k: usize| u32_at(b, base + 8 + 4 * k).map(|v| v as usize);
        let (calls_n, slots_n, actions_n, atrig_n, props_n, ptrig_n, always_n) =
            (n(0)?, n(3)?, n(4)?, n(5)?, n(6)?, n(7)?, n(8)?);
        if calls_n > 0xffff || slots_n > 0x7fff || actions_n > 0x7fff {
            return Err("more calls or actions than a user holds".into());
        }
        let trig =
            base.checked_add(usize_of(u64_at(b, base + 0x30)?)?).ok_or("its trigger table lies past the users")?;
        let mut at = base + USER_HEADER;
        let mut local = Vec::with_capacity(local_count);
        for r in records(b, at, local_count, 8, end)? {
            let off = u64_at(r, 0)?;
            local.push((off, db.name(off)?));
        }
        at += 8 * local_count;
        let params = b
            .get(at..at + 4 * db.user_params)
            .filter(|_| at + 4 * db.user_params <= end)
            .ok_or("a table past its user")?;
        at += 4 * db.user_params;
        at = align(at + 2 * calls_n, 4);
        let calls_at = at;
        let mut calls = Vec::with_capacity(calls_n);
        for raw in records(b, calls_at, calls_n, CALL, end)? {
            let container = u16_at(raw, 10)? & 1 != 0;
            let param = usize_of(u64_at(raw, 0x20)?)?;
            calls.push(Call { raw, key: db.name(u64_at(raw, 0)?)?, container, parent: i32_at(raw, 16)?, param });
        }
        let cont_at = calls_at + CALL * calls_n;
        if trig < cont_at || trig > end {
            return Err("its trigger table lies outside it".into());
        }
        let containers = &b[cont_at..trig];
        let mut in_ranges = 0usize;
        for (i, c) in calls.iter().enumerate() {
            if c.parent >= 0 && c.parent as usize >= i {
                return Err("a call whose parent is not before it".into());
            }
            if c.container {
                container_size(containers, c.param)?;
                // (its children's range: empty, or calls of this user; the ranges of all its containers add up to at
                // most its calls, as in every user of the game's file, so the merge's walk of them stays linear)
                if let Some((f, l)) = children(containers, c.param)? {
                    if l >= calls.len() {
                        return Err("a container whose children are past its calls".into());
                    }
                    in_ranges += l - f + 1;
                    if in_ranges > calls.len() {
                        return Err("containers whose children add up to more than its calls".into());
                    }
                }
            }
        }
        let slot_recs = records(b, trig, slots_n, SLOT, end)?;
        let acts_at = trig + SLOT * slots_n;
        let act_recs = records(b, acts_at, actions_n, ACTION, end)?;
        let atrig_at = acts_at + ACTION * actions_n;
        let atrig = records(b, atrig_at, atrig_n, ACTION_TRIGGER, end)?;
        let props_at = atrig_at + ACTION_TRIGGER * atrig_n;
        let prop_recs = records(b, props_at, props_n, PROPERTY, end)?;
        let ptrig_at = props_at + PROPERTY * props_n;
        let ptrig = records(b, ptrig_at, ptrig_n, PROPERTY_TRIGGER, end)?;
        let always_at = ptrig_at + PROPERTY_TRIGGER * ptrig_n;
        let always = records(b, always_at, always_n, ALWAYS_TRIGGER, end)?;
        // (each action in one slot's range and each trigger in one range, as in the game's file: ranges that add up to
        // more than their table, overlapping, are refused before they are read)
        let (mut in_slots, mut in_actions, mut in_props) = (0usize, 0usize, 0usize);
        let over = || String::from("ranges that overlap: more of them than the table holds");
        let mut slots = Vec::with_capacity(slots_n);
        for raw in slot_recs {
            let mut actions = Vec::new();
            let first = i64::from(u16_at(raw, 8)? as i16);
            let last = i64::from(u16_at(raw, 10)? as i16);
            if let Some((f, l)) = range(first, last, act_recs.len())? {
                in_slots += l - f + 1;
                if in_slots > act_recs.len() {
                    return Err(over());
                }
                for &a in &act_recs[f..=l] {
                    let t = range(i64::from(u16_at(a, 8)? as i16), i64::from(i32_at(a, 12)?), atrig.len())?;
                    in_actions += t.map_or(0, |(f, l)| l - f + 1);
                    if in_actions > atrig.len() {
                        return Err(over());
                    }
                    actions.push(Action {
                        raw: a,
                        name: db.name(u64_at(a, 0)?)?,
                        triggers: t.map(|(f, l)| atrig[f..=l].to_vec()).unwrap_or_default(),
                    });
                }
            }
            slots.push(Slot { raw, name: db.name(u64_at(raw, 0)?)?, actions });
        }
        let mut properties = Vec::with_capacity(props_n);
        for raw in prop_recs {
            let t = range(i64::from(i32_at(raw, 12)?), i64::from(i32_at(raw, 16)?), ptrig.len())?;
            in_props += t.map_or(0, |(f, l)| l - f + 1);
            if in_props > ptrig.len() {
                return Err(over());
            }
            properties.push(Property {
                raw,
                name: db.name(u64_at(raw, 0)?)?,
                triggers: t.map(|(f, l)| ptrig[f..=l].to_vec()).unwrap_or_default(),
            });
        }
        for t in atrig.iter().chain(&ptrig).chain(&always) {
            let off = usize_of(u64_at(t, 8)?)?;
            if off % CALL != 0 || off / CALL >= calls.len() {
                return Err("a trigger names no call of it".into());
            }
        }
        Ok(User { header, local, params, calls, containers, slots, properties, always })
    }

    /// Each call's whether it is a voice line: an asset in a voice group ([`Db::voice`], read only here, for an op
    /// that asks), or a container of children that all are (a container of none, or one whose ranges come back to it,
    /// is not). Each container's range is walked once.
    fn voiced(&self, db: &Db<'_>) -> Result<Vec<bool>, String> {
        let n = self.calls.len();
        let kids = |i: usize| {
            let c = &self.calls[i];
            if c.container { children(self.containers, c.param).ok().flatten() } else { None }
        };
        // (0 not seen, 1 being walked, 2 done: a child still being walked is in a loop, and counts as no voice)
        let (mut state, mut voiced) = (vec![0u8; n], vec![false; n]);
        for start in 0..n {
            let mut work = vec![(start, false)];
            while let Some((i, back)) = work.pop() {
                if back {
                    voiced[i] = kids(i).is_some_and(|(f, l)| (f..=l).all(|j| state[j] == 2 && voiced[j]));
                    state[i] = 2;
                    continue;
                }
                if state[i] != 0 {
                    continue;
                }
                state[i] = 1;
                if !self.calls[i].container {
                    voiced[i] = db.voice(self.calls[i].param)?;
                    state[i] = 2;
                    continue;
                }
                work.push((i, true));
                if let Some((f, l)) = kids(i) {
                    work.extend((f..=l).filter(|&j| state[j] == 0).map(|j| (j, false)));
                }
            }
        }
        Ok(voiced)
    }

    /// The index of a top-level call of this key.
    fn top_calls(&self) -> HashMap<&'a str, usize> {
        let mut m = HashMap::new();
        for (i, c) in self.calls.iter().enumerate() {
            if c.parent < 0 {
                m.entry(c.key).or_insert(i);
            }
        }
        m
    }
}

/// A container's size at `at` among a user's containers, by its type: the kinds the merge copies.
fn container_size(containers: &[u8], at: usize) -> Result<usize, String> {
    let kind = *containers.get(at).ok_or("a container past its user")?;
    let size = match kind {
        0 => 0x20,
        1 | 2 | 4 => 0x10,
        3 if containers.get(at + 1) == Some(&1) => 0x20,
        3 => 0x10,
        5 => return Err("a grid container, which the merge does not copy yet".into()),
        6 => return Err("a jump container, which the merge does not copy yet".into()),
        k => return Err(format!("a container of unknown type {k}")),
    };
    if at + size > containers.len() {
        return Err("a container past its user".into());
    }
    Ok(size)
}

/// Numbers for sounds, one for each distinct sound: [`sounds`] of two sets with one table compare.
#[derive(Default)]
struct SoundIds {
    ids: HashMap<Vec<u8>, u32>,
    next: u32,
}

impl SoundIds {
    /// A number no other sound has.
    fn alone(&mut self) -> u32 {
        self.next += 1;
        self.next
    }

    /// The number of the sound of these bytes.
    fn of(&mut self, sound: Vec<u8>) -> u32 {
        if let Some(&id) = self.ids.get(&sound) {
            return id;
        }
        let id = self.alone();
        self.ids.insert(sound, id);
        id
    }
}

/// The sounds of the calls `which` as numbers, by call (none for one neither there nor held by one there): two calls of
/// one number play the same. A sound is its call's record without what is its user's own: the key and its CRC-32, its
/// place among its user's assets, the parent and the GUID (an asset's parameters stay an offset into the file's one
/// table, which a copy keeps). A container's is its record without its place among its user's containers, its container
/// record without its children's places, then its children's numbers. So a copy `map` made has the sound it copies (a
/// set an earlier op made still knows its copies), and two sets' identical sounds are one. A container in a loop is
/// like no other, and so is what holds it.
fn sounds(
    u: &User<'_>,
    which: impl IntoIterator<Item = usize>,
    ids: &mut SoundIds,
) -> Result<Vec<Option<u32>>, String> {
    // (each call made once, a container after its children, however deep: linear in the calls, as User::read's ranges
    // are. A child not made when its container is, is one the walk is still in: a loop)
    let (mut made, mut open) = (vec![None; u.calls.len()], vec![false; u.calls.len()]);
    let mut work = Vec::new();
    for start in which {
        work.push((start, false));
        while let Some((i, back)) = work.pop() {
            if !back && (open[i] || made[i].is_some()) {
                continue;
            }
            let c = &u.calls[i];
            let kids = if c.container { children(u.containers, c.param)? } else { None };
            if let (Some((f, l)), false) = (kids, back) {
                open[i] = true;
                work.push((i, true));
                work.extend((f..=l).map(|j| (j, false)));
                continue;
            }
            let mut s = Vec::with_capacity(2 * CALL);
            s.extend_from_slice(&c.raw[10..16]);
            s.extend_from_slice(&c.raw[28..32]);
            if c.container {
                s.extend_from_slice(&c.raw[0x28..CALL]);
                let k = s.len();
                s.extend_from_slice(&u.containers[c.param..c.param + container_size(u.containers, c.param)?]);
                s[k + 4..k + 12].fill(0);
                for j in kids.map_or(0..0, |(f, l)| f..l + 1) {
                    s.extend_from_slice(&made[j].unwrap_or_else(|| ids.alone()).to_le_bytes());
                }
            } else {
                s.extend_from_slice(&c.raw[0x20..CALL]);
            }
            made[i] = Some(ids.of(s));
        }
    }
    Ok(made)
}

/// The first and last child of the container at `at` (its range checked by [`User::read`] to lie in its user's calls),
/// or none (an empty range: a negative first or last, or a last before the first).
fn children(containers: &[u8], at: usize) -> Result<Option<(usize, usize)>, String> {
    let (f, l) = (i32_at(containers, at + 4)?, i32_at(containers, at + 8)?);
    Ok((f >= 0 && l >= f).then_some((f as usize, l as usize)))
}

fn put_u16(v: &mut [u8], at: usize, x: u16) {
    v[at..at + 2].copy_from_slice(&x.to_le_bytes());
}

fn put_u32(v: &mut [u8], at: usize, x: u32) {
    v[at..at + 4].copy_from_slice(&x.to_le_bytes());
}

fn put_u64(v: &mut [u8], at: usize, x: u64) {
    v[at..at + 8].copy_from_slice(&x.to_le_bytes());
}

/// GUIDs the new user has, each new one moved off one it has already (the game tells calls and triggers apart by
/// them).
struct Guids(HashSet<u32>);

impl Guids {
    fn with_capacity(n: usize) -> Guids {
        Guids(HashSet::with_capacity(n))
    }

    /// `g`, or the next value after it that is not taken yet (a set holds far fewer than 2^32, so it ends).
    fn take(&mut self, mut g: u32) -> u32 {
        while !self.0.insert(g) {
            g = g.wrapping_add(1);
        }
        g
    }
}

/// A trigger's record with its call moved to `call` and its GUID made unique.
fn trigger(raw: &[u8], call: usize, guids: &mut Guids) -> Vec<u8> {
    let mut t = raw.to_vec();
    put_u32(&mut t, 0, guids.take(u32::from_le_bytes([raw[0], raw[1], raw[2], raw[3]])));
    put_u64(&mut t, 8, (call * CALL) as u64);
    t
}

/// An own action or property of a merged user: whether the used set has it too, its triggers written.
type Written<'a> = (bool, Vec<&'a [u8]>);

/// The records of `ts` that `f` takes.
fn pick<'a>(ts: &[&'a [u8]], f: impl Fn(&[u8]) -> bool) -> Vec<&'a [u8]> {
    ts.iter().copied().filter(|t| f(t)).collect()
}

/// A merged user's slot as it is written: the slot's record, then each action's record and its triggers' records.
type NewSlot<'a> = (&'a [u8], Vec<(&'a [u8], Vec<Vec<u8>>)>);

/// Where a merged user's call comes from: the used set's calls, its own kept, or a copy made for its `map`.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Src {
    Theirs,
    Own,
    /// The copy of that index among the copies.
    Mapped(usize),
}

/// A copy of a call of the used set a merged user's `map` writes: the call copied (its index), its parent in the new
/// user (-1 at the top), the own call whose key it takes (the top one alone), and a container's children copied (their
/// first and last index in the new user).
struct MapCopy {
    of: usize,
    parent: i32,
    key: Option<usize>,
    range: Option<(usize, usize)>,
}

/// The user `own` with the sounds of `uses`, its own as the fallback: the new user's bytes, its offsets relative to its
/// start (the module's doc says what it holds). `voiced`: each own call's whether it is a voice line (User::voiced),
/// read for `voices: theirs` alone (empty otherwise).
fn merged_user(own: &User<'_>, uses: &User<'_>, how: &OwnSounds, voiced: &[bool]) -> Result<Vec<u8>, String> {
    let theirs = uses.top_calls();
    let call_of = |raw: &[u8]| (u64::from_le_bytes(raw[8..16].try_into().unwrap_or([0; 8])) as usize) / CALL;
    let key_of = |t: &[u8]| own.calls.get(call_of(t)).map_or("", |c| c.key);
    // (the author's say over its own sounds, by name: a dropped one never plays, a kept one (not dropped) plays
    // wherever its trigger is, beside that set's for the same moment)
    let dropped = |k: &str| how.drop.iter().any(|p| glob(p.as_bytes(), k.as_bytes()));
    let kept_by = |k: &str| !dropped(k) && how.keep.iter().any(|p| glob(p.as_bytes(), k.as_bytes()));
    // (that set's sounds no trigger plays (`skip`, the author's say over that set's): a trigger of its own of such a
    // call, nor one of this set's that would play it; the call stays, for the game's code asking for it by key)
    let skipped = |k: &str| how.skip.iter().any(|p| glob(p.as_bytes(), k.as_bytes()));
    let their_skipped = |t: &[u8]| uses.calls.get(call_of(t)).is_some_and(|c| skipped(c.key));
    // (its own triggers that are written. By the rule (`how.own`): an action that set lacks by its slot and name
    // (`all`), or only by its name in any slot, an action being a moment of the actor's (a roll, a swing) the game
    // fires under several slots at once, and of its triggers, where one plays a sound that set has (a moment that set
    // sounds), only those (`moves`); a property that set lacks; an always trigger whose key that set does not play
    // always itself; none (`none`). Then every trigger of a kept name, and none of a dropped one. A kept trigger of an
    // action or property that set has too goes into that set's)
    let their_actions: HashSet<(&str, &str)> =
        uses.slots.iter().flat_map(|s| s.actions.iter().map(move |a| (s.name, a.name))).collect();
    let their_names: HashSet<&str> = uses.slots.iter().flat_map(|s| s.actions.iter().map(|a| a.name)).collect();
    let their_props: HashSet<&str> = uses.properties.iter().map(|p| p.name).collect();
    let always_theirs: HashSet<&str> = uses.always.iter().map(|t| uses.calls[call_of(t)].key).collect();
    // (its own sounds played as that set's (`map`, the author's say): a top-level call of its own of a name a pattern
    // takes (the first that does), not dropped, of a key that set lacks, is written as that set's call of the sound the
    // pattern names under its own key, so the game's code asking for it by key plays that set's sound, and so does a
    // trigger of it the rule writes (as for any sound of its own; `keep` writes it whatever the rule). A copy of a
    // `skip` name plays: `skip` leaves out triggers of that set's own call)
    if let Some((_, t)) = how.map.iter().find(|(_, t)| !theirs.contains_key(t.as_str())) {
        return Err(format!("its \"map\" names {t}, which is no sound of the set it uses"));
    }
    let mut mapped: Vec<Option<usize>> = (own.calls.iter())
        .map(|c| {
            if c.parent >= 0 || dropped(c.key) || theirs.contains_key(c.key) {
                return None;
            }
            let (_, t) = how.map.iter().find(|(p, _)| glob(p.as_bytes(), c.key.as_bytes()))?;
            theirs.get(t.as_str()).copied()
        })
        .collect();
    // (its own voice lines left out (`voices: theirs`): a voice line of its own (User::voiced) of a key that set lacks,
    // neither kept nor mapped, is no call of the new user and no trigger of its own plays it; that set's voice lines
    // play where it has them, its own effects as the rule says)
    let silenced = |i: usize| {
        voiced.get(i).copied().unwrap_or(false)
            && own.calls.get(i).is_some_and(|c| !theirs.contains_key(c.key) && !kept_by(c.key))
            && mapped.get(i).is_some_and(Option::is_none)
    };
    let has_theirs = |t: &[u8]| theirs.contains_key(key_of(t));
    let writes = |whole: bool, shared: bool, t: &[u8]| {
        let k = key_of(t);
        !dropped(k)
            && !silenced(call_of(t))
            && !(has_theirs(t) && skipped(k))
            && ((whole && (!shared || has_theirs(t))) || kept_by(k))
    };
    // (each own action: whether that set has its slot and name, whether the rule writes it, its triggers written)
    let own_actions: Vec<Vec<Written<'_>>> = (own.slots.iter())
        .map(|s| {
            (s.actions.iter())
                .map(|a| {
                    let same = their_actions.contains(&(s.name, a.name));
                    let whole = !same
                        && match how.own {
                            Own::All => true,
                            Own::Moves => !their_names.contains(a.name),
                            Own::None => false,
                        };
                    // (shared: a trigger written at a sound that set has, so that set's sound plays for the moment;
                    // one skipped or dropped plays nothing, and its own triggers play)
                    let shared = how.own == Own::Moves
                        && a.triggers.iter().any(|t| has_theirs(t) && !skipped(key_of(t)) && !dropped(key_of(t)));
                    (same, pick(&a.triggers, |t| writes(whole, shared, t)))
                })
                .collect()
        })
        .collect();
    let own_props: Vec<Written<'_>> = (own.properties.iter())
        .map(|p| {
            let same = their_props.contains(p.name);
            let whole = !same && how.own != Own::None;
            (same, pick(&p.triggers, |t| writes(whole, false, t)))
        })
        .collect();
    let own_always: Vec<&[u8]> = (own.always.iter().copied())
        .filter(|t| {
            let k = key_of(t);
            !silenced(call_of(t))
                && !(theirs.contains_key(k) && skipped(k))
                && !always_theirs.contains(k)
                && (kept_by(k) || (!dropped(k) && how.own != Own::None))
        })
        .collect();
    // (each of its own calls kept: the top-level ones whose key that set lacks (but by `none`, those of a kept name;
    // and none of a dropped name), and a call of a container that set's call of the same key took that one of its
    // written triggers plays straight and whose key that set lacks (its own sound for that trigger); then each kept
    // call's children, and every call in a kept container's range, so its range stays one run of calls (each of them
    // kept whatever `drop`, `voices` or `map` say of it: those name a sound with what it holds; a member of a kept
    // group plays with the group). A key that set has only as a child call is "lacked": the user then holds it twice,
    // and the game's search by key finds either; the game's file has its keys once per user, so a set has such a key
    // only where its own children share a top key's)
    let named: HashSet<usize> = (own_actions.iter().flatten().flat_map(|(_, t)| t))
        .chain(own_props.iter().flat_map(|(_, t)| t))
        .chain(&own_always)
        .map(|t| call_of(t))
        .collect();
    let mut kept: Vec<bool> = (own.calls.iter().enumerate())
        .map(|(i, c)| {
            !theirs.contains_key(c.key)
                && !dropped(c.key)
                && mapped[i].is_none()
                && ((c.parent < 0 && !silenced(i) && (how.own != Own::None || kept_by(c.key))) || named.contains(&i))
        })
        .collect();
    // (each call's children by their parent; a kept call taken once, its children and range then kept: the ranges add
    // up to at most the calls, User::read)
    let mut kids: Vec<Vec<usize>> = vec![Vec::new(); own.calls.len()];
    for (i, c) in own.calls.iter().enumerate() {
        if c.parent >= 0 {
            kids[c.parent as usize].push(i);
        }
    }
    let mut work: Vec<usize> = (0..kept.len()).filter(|&i| kept[i]).collect();
    while let Some(i) = work.pop() {
        let c = &own.calls[i];
        let range = if c.container { children(own.containers, c.param)? } else { None };
        for j in kids[i].iter().copied().chain(range.map_or(0..0, |(f, l)| f..l + 1)) {
            if !kept[j] {
                kept[j] = true;
                work.push(j);
            }
        }
    }
    // (a mapped call a kept call's range holds (a jump container's: the game's file has jumps whose range names a
    // top-level call) stays its own, written once: the key not twice in the user, the jump's range kept whole)
    for (m, k) in mapped.iter_mut().zip(&kept) {
        if *k {
            *m = None;
        }
    }
    let first_own = uses.calls.len();
    let mut own_at = vec![usize::MAX; own.calls.len()];
    let mut n = first_own;
    for (i, k) in kept.iter().enumerate() {
        if *k {
            own_at[i] = n;
            n += 1;
        }
    }
    // (each mapped call after them: a copy of that set's call, and of a container its children (their own run of calls,
    // each container's range its own, as User::read wants), level by level)
    let mut copies: Vec<MapCopy> = Vec::new();
    let mut mapped_at = vec![usize::MAX; own.calls.len()];
    for (i, t) in mapped.iter().enumerate() {
        let Some(t) = *t else { continue };
        let root = copies.len();
        mapped_at[i] = n + root;
        copies.push(MapCopy { of: t, parent: -1, key: Some(i), range: None });
        let mut x = root;
        while x < copies.len() {
            let c = &uses.calls[copies[x].of];
            if let Some((f, l)) = if c.container { children(uses.containers, c.param)? } else { None } {
                let first = n + copies.len();
                for j in f..=l {
                    copies.push(MapCopy { of: j, parent: (n + x) as i32, key: None, range: None });
                }
                copies[x].range = Some((first, n + copies.len() - 1));
            }
            if n + copies.len() > 0xffff {
                return Err("the two sets have more calls than one holds".into());
            }
            x += 1;
        }
    }
    let n = n + copies.len();
    if n > 0xffff {
        return Err("the two sets have more calls than one holds".into());
    }
    // (an own trigger's call: kept, else mapped, else that set's of the same key)
    let own_call = |i: usize| -> Option<usize> {
        if kept[i] {
            Some(own_at[i])
        } else if mapped_at[i] != usize::MAX {
            Some(mapped_at[i])
        } else {
            theirs.get(own.calls[i].key).copied()
        }
    };
    // (the sound an own trigger at its call `i`, written at `c`, plays: its own call's when kept, else that set's call
    // it is written at or its `map` copy is of. One that set plays itself at that moment (its action of that name in
    // any slot, its property, always) is not written: a kept name that set has too, one mapped to a sound that set
    // plays then, or a copy an earlier op's `map` made would sound twice at once. Its own repeats stay: two of its
    // triggers of one sound are two moments)
    let mut ids = SoundIds::default();
    let their_sound = sounds(uses, 0..uses.calls.len(), &mut ids)?;
    // (its own that its written triggers play, in the calls' order: the same file each time)
    let own_sound = sounds(own, (0..own.calls.len()).filter(|i| named.contains(i)), &mut ids)?;
    let plays = |i: usize, c: usize| if kept[i] { own_sound[i] } else { their_sound[mapped[i].unwrap_or(c)] };
    let their_plays = |ts: &[&[u8]]| -> Vec<Option<u32>> {
        ts.iter().filter(|t| !their_skipped(t)).map(|t| their_sound[call_of(t)]).collect()
    };
    let mut their_at: HashMap<&str, HashSet<Option<u32>>> = HashMap::new();
    for a in uses.slots.iter().flat_map(|s| &s.actions) {
        their_at.entry(a.name).or_default().extend(their_plays(&a.triggers));
    }
    let mut their_prop_at: HashMap<&str, HashSet<Option<u32>>> = HashMap::new();
    for p in &uses.properties {
        their_prop_at.entry(p.name).or_default().extend(their_plays(&p.triggers));
    }
    let their_always_at: HashSet<Option<u32>> = their_plays(&uses.always).into_iter().collect();
    let none = HashSet::new();
    let written = |ts: &[&[u8]], had: &HashSet<Option<u32>>, guids: &mut Guids| -> Vec<Vec<u8>> {
        (ts.iter())
            .filter_map(|t| own_call(call_of(t)).map(|c| (t, c)))
            .filter(|&(t, c)| !had.contains(&plays(call_of(t), c)))
            .map(|(t, c)| trigger(t, c, guids))
            .collect()
    };

    // the calls, then the containers
    let order: Vec<(&Call<'_>, Src)> = (uses.calls.iter().map(|c| (c, Src::Theirs)))
        .chain(own.calls.iter().zip(&kept).filter(|(_, k)| **k).map(|(c, _)| (c, Src::Own)))
        .chain(copies.iter().enumerate().map(|(x, cp)| (&uses.calls[cp.of], Src::Mapped(x))))
        .collect();
    let key_at = |at: usize| match order[at].1 {
        Src::Mapped(x) => copies[x].key.map_or(order[at].0.key, |i| own.calls[i].key),
        _ => order[at].0.key,
    };
    let map = |is_own: bool, i: i32| -> i32 {
        if i < 0 {
            i
        } else if is_own {
            own_at.get(i as usize).copied().filter(|&v| v != usize::MAX).map_or(-1, |v| v as i32)
        } else {
            i
        }
    };
    let mut calls = Vec::with_capacity(order.len() * CALL);
    let mut containers = Vec::with_capacity(own.containers.len() + uses.containers.len());
    let (mut assets, mut randoms) = (0i32, 0u32);
    let mut guids = Guids::with_capacity(order.len());
    for &(c, from) in &order {
        let is_own = from == Src::Own;
        // (each record copied into its table, then changed there)
        let at = calls.len();
        calls.extend_from_slice(c.raw);
        let r = &mut calls[at..at + CALL];
        if c.container {
            let src = if is_own { own.containers } else { uses.containers };
            let size = container_size(src, c.param)?;
            let k_at = containers.len();
            containers.extend_from_slice(&src[c.param..c.param + size]);
            let k = &mut containers[k_at..];
            if k[0] == 2 {
                randoms += 1;
            }
            let (first, last) = (i32_at(k, 4)?, i32_at(k, 8)?);
            for f in [4, 8] {
                let v = i32::from_le_bytes([k[f], k[f + 1], k[f + 2], k[f + 3]]);
                put_u32(k, f, map(is_own, v) as u32);
            }
            // (an own empty range of two calls, the last before the first (a damaged file's): (-1, -1), since its ends
            // mapped could come out in either order)
            if is_own && first >= 0 && last >= 0 && last < first {
                put_u32(k, 4, u32::MAX);
                put_u32(k, 8, u32::MAX);
            }
            // (a copy's children: its own copies, else none)
            if let Src::Mapped(x) = from {
                let (f, l) = copies[x].range.map_or((-1, -1), |(f, l)| (f as i32, l as i32));
                put_u32(k, 4, f as u32);
                put_u32(k, 8, l as u32);
            }
            put_u64(r, 0x20, k_at as u64);
            put_u16(r, 8, 0xffff);
        } else {
            let a = u16::try_from(assets).map_err(|_| "the two sets have more assets than one holds")?;
            put_u16(r, 8, a);
            assets += 1;
        }
        match from {
            Src::Mapped(x) => {
                put_u32(r, 16, copies[x].parent as u32);
                // (a mapped call: its own key and the key's CRC-32, the game's search by key finding it)
                if let Some(i) = copies[x].key {
                    r[..8].copy_from_slice(&own.calls[i].raw[..8]);
                    r[24..28].copy_from_slice(&own.calls[i].raw[24..28]);
                }
            }
            _ => put_u32(r, 16, map(is_own, c.parent) as u32),
        }
        let g = guids.take(u32::from_le_bytes([r[20], r[21], r[22], r[23]]));
        put_u32(r, 20, g);
    }
    let mut sorted: Vec<usize> = (0..order.len()).collect();
    sorted.sort_by(|&a, &b| key_at(a).as_bytes().cmp(key_at(b).as_bytes()));

    // the action slots: that set's, then its own that set lacks; in each, that set's actions, then its own it lacks
    let triggers_n = |u: &User<'_>| {
        u.slots.iter().flat_map(|s| &s.actions).map(|a| a.triggers.len()).sum::<usize>()
            + u.properties.iter().map(|p| p.triggers.len()).sum::<usize>()
            + u.always.len()
    };
    let mut guids = Guids::with_capacity(triggers_n(own) + triggers_n(uses));
    let mut slots: Vec<NewSlot<'_>> = Vec::new();
    let mut slot_of: BTreeMap<&str, usize> = BTreeMap::new();
    let mut action_of: HashMap<(&str, &str), (usize, usize)> = HashMap::new();
    for s in &uses.slots {
        for (j, a) in s.actions.iter().enumerate() {
            action_of.insert((s.name, a.name), (slots.len(), j));
        }
        slot_of.insert(s.name, slots.len());
        let acts = s
            .actions
            .iter()
            .map(|a| {
                let t = a.triggers.iter().filter(|t| !their_skipped(t));
                (a.raw, t.map(|t| trigger(t, call_of(t), &mut guids)).collect())
            })
            .collect();
        slots.push((s.raw, acts));
    }
    for (s, acts) in own.slots.iter().zip(&own_actions) {
        let mut mine: Vec<(&[u8], Vec<Vec<u8>>)> = Vec::new();
        for (a, (same, w)) in s.actions.iter().zip(acts) {
            let t = written(w, their_at.get(a.name).unwrap_or(&none), &mut guids);
            if *same {
                if let Some(&(k, j)) = action_of.get(&(s.name, a.name)) {
                    slots[k].1[j].1.extend(t);
                }
            } else if !t.is_empty() {
                mine.push((a.raw, t));
            }
        }
        match slot_of.get(s.name) {
            Some(&k) => slots[k].1.extend(mine),
            None if !mine.is_empty() => {
                slot_of.insert(s.name, slots.len());
                slots.push((s.raw, mine));
            }
            None => {}
        }
    }
    // the properties: that set's, then its own that set lacks
    let mut props: Vec<(&[u8], Vec<Vec<u8>>)> = uses
        .properties
        .iter()
        .map(|p| {
            let t = p.triggers.iter().filter(|t| !their_skipped(t));
            (p.raw, t.map(|t| trigger(t, call_of(t), &mut guids)).collect())
        })
        .collect();
    let prop_of: HashMap<&str, usize> = uses.properties.iter().enumerate().map(|(i, p)| (p.name, i)).collect();
    for (p, (same, w)) in own.properties.iter().zip(&own_props) {
        let t = written(w, their_prop_at.get(p.name).unwrap_or(&none), &mut guids);
        if *same {
            if let Some(&k) = prop_of.get(p.name) {
                props[k].1.extend(t);
            }
        } else if !t.is_empty() {
            props.push((p.raw, t));
        }
    }
    // the always triggers: that set's, then its own written (at a kept call, else at that set's call of its key; by the
    // rule none of a key that set plays always itself, kept call or not: that set's own say when the key plays, the
    // key played once)
    let mut always: Vec<Vec<u8>> =
        uses.always.iter().filter(|t| !their_skipped(t)).map(|t| trigger(t, call_of(t), &mut guids)).collect();
    always.extend(written(&own_always, &their_always_at, &mut guids));
    // the local properties: both sets' names, sorted by their bytes
    let mut local: BTreeMap<&[u8], u64> = BTreeMap::new();
    for (off, name) in own.local.iter().chain(&uses.local) {
        local.entry(name.as_bytes()).or_insert(*off);
    }
    if local.len() > 0x7fff {
        return Err("the two sets have more local properties than one holds".into());
    }

    // (no action of no trigger, slot of no action or property of no trigger: the game's file has none (not one of its
    // 1,058 slots or 104 properties), and the game takes one down (an action `skip` left with none did, in a run))
    for s in &mut slots {
        s.1.retain(|a| !a.1.is_empty());
    }
    slots.retain(|s| !s.1.is_empty());
    props.retain(|p| !p.1.is_empty());
    let (n_actions, n_atrig): (usize, usize) =
        slots.iter().fold((0, 0), |(a, t), s| (a + s.1.len(), t + s.1.iter().map(|x| x.1.len()).sum::<usize>()));
    let n_ptrig: usize = props.iter().map(|p| p.1.len()).sum();
    if n_actions > 0x7fff || n_atrig > 0x7fff || slots.len() > 0x7fff {
        return Err("the two sets have more actions than one holds".into());
    }
    let mut out = own.header.to_vec();
    put_u32(&mut out, 0, 0);
    put_u16(&mut out, 4, local.len() as u16);
    let counts = [
        order.len(),
        assets as usize,
        randoms as usize,
        slots.len(),
        n_actions,
        n_atrig,
        props.len(),
        n_ptrig,
        always.len(),
    ];
    for (k, v) in counts.iter().enumerate() {
        put_u32(&mut out, 8 + 4 * k, *v as u32);
    }
    put_u32(&mut out, 0x2c, 0);
    for off in local.values() {
        out.extend_from_slice(&off.to_le_bytes());
    }
    out.extend_from_slice(own.params);
    for i in &sorted {
        out.extend_from_slice(&(*i as u16).to_le_bytes());
    }
    out.resize(align(out.len(), 4), 0);
    out.extend_from_slice(&calls);
    out.extend_from_slice(&containers);
    out.resize(align(out.len(), 8), 0);
    let trig = out.len();
    put_u64(&mut out, 0x30, trig as u64);
    // (every slot, action and property holds one at least, the empty ones left out above: each range is a run)
    let mut action_at = 0usize;
    for (raw, acts) in &slots {
        let mut r = raw.to_vec();
        put_u16(&mut r, 8, action_at as u16);
        put_u16(&mut r, 10, (action_at + acts.len() - 1) as u16);
        action_at += acts.len();
        out.extend_from_slice(&r);
    }
    let mut trigger_at = 0usize;
    for (raw, triggers) in slots.iter().flat_map(|s| &s.1) {
        let mut r = raw.to_vec();
        put_u16(&mut r, 8, trigger_at as u16);
        put_u32(&mut r, 12, (trigger_at + triggers.len() - 1) as u32);
        trigger_at += triggers.len();
        out.extend_from_slice(&r);
    }
    for t in slots.iter().flat_map(|s| &s.1).flat_map(|a| &a.1) {
        out.extend_from_slice(t);
    }
    let mut ptrig_at = 0usize;
    for (raw, triggers) in &props {
        let mut r = raw.to_vec();
        put_u32(&mut r, 12, ptrig_at as u32);
        put_u32(&mut r, 16, (ptrig_at + triggers.len() - 1) as u32);
        ptrig_at += triggers.len();
        out.extend_from_slice(&r);
    }
    for t in props.iter().flat_map(|p| &p.1) {
        out.extend_from_slice(t);
    }
    for t in &always {
        out.extend_from_slice(t);
    }
    out.resize(align(out.len(), 16), 0);
    Ok(out)
}

/// The sound links `b` with the sound set `user` playing the sounds of the set `uses`, its own as `how` says where that
/// set has none (the module's doc). The new user is put before the condition table and named by `user`'s offset.
pub fn fallback(b: &[u8], user: &str, uses: &str, how: &OwnSounds) -> Result<Vec<u8>, String> {
    if user == uses {
        return Err(format!("the set {user} would use its own sounds"));
    }
    let db = Db::read(b)?;
    let (i, own) = db.user(user)?;
    let (_, theirs) = db.user(uses)?;
    let voiced = if how.voices == Voices::Theirs { own.voiced(&db)? } else { Vec::new() };
    let made = merged_user(&own, &theirs, how, &voiced)?;
    let at = db.conditions;
    if at % 8 != 0 {
        return Err("its condition table is not aligned to 8".into());
    }
    let grow = made.len();
    let size = u32::try_from(db.size + grow).map_err(|_| "the sound links would grow past 4 GiB")?;
    let mut out = Vec::with_capacity(b.len() + grow);
    out.extend_from_slice(&b[..at]);
    out.extend_from_slice(&made);
    out.extend_from_slice(&b[at..]);
    put_u32(&mut out, 4, size);
    put_u64(&mut out, 0x50, (db.conditions + grow) as u64);
    put_u64(&mut out, 0x58, (db.names + grow) as u64);
    put_u64(&mut out, db.offsets_at + 8 * i, at as u64);
    Ok(out)
}

/// What [`apply`] made of a sound links file.
#[derive(Debug, Default)]
pub struct Applied {
    /// The file written again, `None` when nothing applied.
    pub links: Option<Vec<u8>>,
    /// How many ops applied.
    pub applied: usize,
    /// Each op that did not apply, and why.
    pub failures: Vec<OpFailure>,
}

/// The sound links `bytes` with the `"links"` patches of `uses` applied in their order, each on what the ones before it
/// made: each `fallback` op's set given the other set's sounds, its own as the fallback ([`fallback`]). Two mods' ops
/// for one set chain: the later's set first, then the earlier's, then the set's own. An op applies only where
/// `listed(set, used set)` says the sound lists hold its half as the links stand when it applies (the set's calls
/// would name sounds of archives it never loads otherwise), and `applied(set, used set)` is told of each op that
/// applied, in order, so the next op's half is judged with it.
#[must_use]
pub fn apply(
    bytes: &[u8],
    uses: &[PatchUse<'_>],
    listed: &dyn Fn(&str, &str) -> bool,
    applied: &dyn Fn(&str, &str),
) -> Applied {
    let mut out = Applied::default();
    let mut cur: Option<Vec<u8>> = None;
    for (u, used) in uses.iter().enumerate() {
        for (k, op) in used.patch.ops.iter().enumerate() {
            let (Some(user), Some(set)) = (op.key.as_deref(), op.value.as_ref().and_then(crate::json::Json::as_str))
            else {
                out.failures.push(OpFailure {
                    patch: u,
                    op: k,
                    why: "a links op names a set and the set it uses".into(),
                });
                continue;
            };
            if !listed(user, set) {
                let why = format!(
                    "the sound lists of the same game version (Product.<n>), as served, do not hold this op's half (the \
                     archives of {set} would not load for {user})"
                );
                out.failures.push(OpFailure { patch: u, op: k, why });
                continue;
            }
            let how = op.sounds.as_deref().cloned().unwrap_or_default();
            match fallback(cur.as_deref().unwrap_or(bytes), user, set, &how) {
                Ok(made) => {
                    cur = Some(made);
                    out.applied += 1;
                    applied(user, set);
                }
                Err(why) => out.failures.push(OpFailure { patch: u, op: k, why }),
            }
        }
    }
    out.links = cur;
    out
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// The rule `"all"`: its own sounds for every trigger the other set lacks.
    fn all() -> OwnSounds {
        OwnSounds { own: Own::All, ..OwnSounds::default() }
    }

    /// A made-up call: key, container (its offset among the containers), parent.
    pub(crate) struct C(pub &'static str, pub Option<u64>, pub i32);
    /// A made-up container: type, first and last child.
    pub(crate) struct K(pub u8, pub i32, pub i32);
    /// A made-up slot: its name, its actions (each its name and its triggers' call indices).
    pub(crate) type MadeSlot = (&'static str, Vec<(&'static str, Vec<usize>)>);
    /// A made-up user: local properties, calls, containers, slots (name, actions (name, triggers' call indices)),
    /// properties (name, triggers' calls), always triggers' calls.
    #[derive(Default)]
    pub(crate) struct U {
        pub name: &'static str,
        pub local: Vec<&'static str>,
        pub calls: Vec<C>,
        pub containers: Vec<K>,
        pub slots: Vec<MadeSlot>,
        pub props: Vec<(&'static str, Vec<usize>)>,
        pub always: Vec<usize>,
        pub param: u32,
        /// Its asset calls in a sound group of voices (`PlayerVoice`, or `ActorVoice` for the set Shadow), the others
        /// in `Player` (or `Actor`): given for any user, the file has the parameter definitions and every asset its
        /// parameters (a volume, then its group).
        pub voices: Vec<&'static str>,
    }

    /// A made-up sound links file of these users (version 0x22, one user parameter, no shared values): the names in
    /// its name table, each user's records as the game lays them out. When a user names voices, the parameter
    /// definitions (a user parameter, then the asset parameters `Volume` and `GroupName`) and the asset parameters of
    /// every asset call (each a mask and two words: a volume, then its group's name) come before the users.
    pub(crate) fn made_up(users: &[U]) -> Vec<u8> {
        let mut names: Vec<u8> = Vec::new();
        let mut name_at: HashMap<String, u64> = HashMap::new();
        let mut name = |s: &str| -> u64 {
            if let Some(&o) = name_at.get(s) {
                return o;
            }
            let o = names.len() as u64;
            names.extend_from_slice(s.as_bytes());
            names.push(0);
            name_at.insert(s.to_owned(), o);
            o
        };
        let mut sorted: Vec<&U> = users.iter().collect();
        sorted.sort_by_key(|u| crc32(u.name.as_bytes()));
        let n = sorted.len();
        let offsets_at = align(HEADER + 4 * n, 8);
        let params_at = align(offsets_at + 8 * n, 8);
        let grouped = users.iter().any(|u| !u.voices.is_empty());
        let assets_n: usize = users.iter().map(|u| u.calls.iter().filter(|c| c.1.is_none()).count()).sum();
        let def_names = b"UserParam\0Volume\0GroupName\0";
        let defs_size = 24 + 3 * 0x18 + def_names.len();
        let assets_at = align(params_at + defs_size, 8);
        let users_at = if grouped { align(assets_at + 16 * assets_n, 16) } else { align(params_at + 0x40, 16) };
        let mut asset_params: Vec<u8> = Vec::new();
        let mut body = Vec::new();
        let mut offsets = Vec::new();
        // (each asset's parameters at an offset of its own in the file's one table, as the game's: none two users')
        let mut param_at = 0x100u64;
        for u in &sorted {
            // (each user's GUIDs counted from one start: two users share some, as the game's may)
            let mut guid = 0x1000u32;
            body.resize(align(body.len(), 16), 0);
            let base = users_at + body.len();
            offsets.push(base as u64);
            let mut h = vec![0u8; USER_HEADER];
            put_u16(&mut h, 4, u.local.len() as u16);
            let ntrig: usize = u.slots.iter().flat_map(|s| &s.1).map(|a| a.1.len()).sum();
            let nact: usize = u.slots.iter().map(|s| s.1.len()).sum();
            let nptrig: usize = u.props.iter().map(|p| p.1.len()).sum();
            let assets = u.calls.iter().filter(|c| c.1.is_none()).count();
            let counts = [u.calls.len(), assets, 0, u.slots.len(), nact, ntrig, u.props.len(), nptrig, u.always.len()];
            for (k, v) in counts.iter().enumerate() {
                put_u32(&mut h, 8 + 4 * k, *v as u32);
            }
            let mut r = h;
            for l in &u.local {
                r.extend_from_slice(&name(l).to_le_bytes());
            }
            r.extend_from_slice(&u.param.to_le_bytes());
            let mut idx: Vec<usize> = (0..u.calls.len()).collect();
            idx.sort_by(|&a, &b| u.calls[a].0.cmp(u.calls[b].0));
            for i in idx {
                r.extend_from_slice(&(i as u16).to_le_bytes());
            }
            r.resize(align(r.len(), 4), 0);
            let mut asset = 0u16;
            for c in &u.calls {
                let mut e = vec![0u8; CALL];
                put_u64(&mut e, 0, name(c.0));
                if c.1.is_some() {
                    put_u16(&mut e, 8, 0xffff);
                    put_u16(&mut e, 10, 1);
                } else {
                    put_u16(&mut e, 8, asset);
                    asset += 1;
                    if grouped {
                        let base = if u.name == "Shadow" { "Actor" } else { "Player" };
                        let group = if u.voices.contains(&c.0) { format!("{base}Voice") } else { base.to_owned() };
                        put_u64(&mut e, 0x20, asset_params.len() as u64);
                        asset_params.extend_from_slice(&3u64.to_le_bytes());
                        asset_params.extend_from_slice(&0u32.to_le_bytes());
                        asset_params.extend_from_slice(&((1u32 << 24) | name(&group) as u32).to_le_bytes());
                    }
                }
                put_u32(&mut e, 16, c.2 as u32);
                put_u32(&mut e, 20, guid);
                guid += 1;
                put_u32(&mut e, 24, crc32(c.0.as_bytes()));
                if !grouped || c.1.is_some() {
                    put_u64(&mut e, 0x20, c.1.unwrap_or(param_at));
                    param_at += 8 * u64::from(c.1.is_none());
                }
                put_u64(&mut e, 0x28, 0x40);
                r.extend_from_slice(&e);
            }
            for k in &u.containers {
                let mut e = vec![0u8; if k.0 == 0 { 0x20 } else { 0x10 }];
                e[0] = k.0;
                put_u32(&mut e, 4, k.1 as u32);
                put_u32(&mut e, 8, k.2 as u32);
                r.extend_from_slice(&e);
            }
            r.resize(align(r.len(), 8), 0);
            let trig = r.len();
            put_u64(&mut r, 0x30, trig as u64);
            let (mut a_at, mut t_at) = (0usize, 0usize);
            for (s, acts) in &u.slots {
                let mut e = vec![0u8; SLOT];
                put_u64(&mut e, 0, name(s));
                put_u16(&mut e, 8, a_at as u16);
                put_u16(&mut e, 10, (a_at + acts.len() - 1) as u16);
                a_at += acts.len();
                r.extend_from_slice(&e);
            }
            for (a, t) in u.slots.iter().flat_map(|s| &s.1) {
                let mut e = vec![0u8; ACTION];
                put_u64(&mut e, 0, name(a));
                put_u16(&mut e, 8, t_at as u16);
                put_u32(&mut e, 12, (t_at + t.len()) as u32 - 1);
                t_at += t.len();
                r.extend_from_slice(&e);
            }
            for c in u.slots.iter().flat_map(|s| &s.1).flat_map(|a| &a.1) {
                let mut e = vec![0u8; ACTION_TRIGGER];
                put_u32(&mut e, 0, guid);
                guid += 1;
                put_u64(&mut e, 8, (c * CALL) as u64);
                r.extend_from_slice(&e);
            }
            let mut p_at = 0usize;
            for (p, t) in &u.props {
                let mut e = vec![0u8; PROPERTY];
                put_u64(&mut e, 0, name(p));
                put_u32(&mut e, 12, p_at as u32);
                put_u32(&mut e, 16, (p_at + t.len()) as u32 - 1);
                p_at += t.len();
                r.extend_from_slice(&e);
            }
            for c in u.props.iter().flat_map(|p| &p.1) {
                let mut e = vec![0u8; PROPERTY_TRIGGER];
                put_u32(&mut e, 0, guid);
                guid += 1;
                put_u64(&mut e, 8, (c * CALL) as u64);
                r.extend_from_slice(&e);
            }
            for c in &u.always {
                let mut e = vec![0u8; ALWAYS_TRIGGER];
                put_u32(&mut e, 0, guid);
                guid += 1;
                put_u64(&mut e, 8, (c * CALL) as u64);
                r.extend_from_slice(&e);
            }
            body.extend_from_slice(&r);
        }
        body.resize(align(body.len(), 16), 0);
        let conditions = users_at + body.len();
        let cond_table = vec![0xccu8; 0x50];
        let names_at = conditions + cond_table.len();
        let size = names_at + names.len();
        let mut f = vec![0u8; users_at];
        f[..4].copy_from_slice(b"XLNK");
        put_u32(&mut f, 4, size as u32);
        put_u32(&mut f, 8, 0x22);
        put_u32(&mut f, 0x48, n as u32);
        put_u64(&mut f, 0x50, conditions as u64);
        put_u64(&mut f, 0x58, names_at as u64);
        for (i, u) in sorted.iter().enumerate() {
            put_u32(&mut f, HEADER + 4 * i, crc32(u.name.as_bytes()));
            put_u64(&mut f, offsets_at + 8 * i, offsets[i]);
        }
        put_u32(&mut f, params_at + 4, 1);
        if grouped {
            put_u32(&mut f, params_at, defs_size as u32);
            put_u32(&mut f, params_at + 8, 2);
            let mut off = 0u64;
            for (i, part) in def_names.split(|&c| c == 0).take(3).enumerate() {
                put_u64(&mut f, params_at + 24 + 0x18 * i, off);
                off += part.len() as u64 + 1;
            }
            f[params_at + 24 + 3 * 0x18..params_at + defs_size].copy_from_slice(def_names);
            f[assets_at..assets_at + asset_params.len()].copy_from_slice(&asset_params);
        }
        f.extend_from_slice(&body);
        f.extend_from_slice(&cond_table);
        f.extend_from_slice(&names);
        f
    }

    pub(crate) fn link() -> U {
        U {
            name: "Hero",
            local: vec!["Speed", "Water"],
            calls: vec![
                C("Step", None, -1),
                C("Climb", Some(0), -1),
                C("Climb_A", None, 1),
                C("Climb_B", None, 1),
                C("Swim", None, -1),
                C("Voice", Some(0x10), -1),
                C("Voice_X", None, 5),
            ],
            containers: vec![K(2, 2, 3), K(0, 6, 6)],
            // (Land the other lacks: its Voice plays the other's Voice, Voice's child Voice_X (the other has none) its
            // own)
            slots: vec![("AS", vec![("Climb", vec![1]), ("Run", vec![0, 5]), ("Swim", vec![4]), ("Land", vec![5, 6])])],
            // (Water the other has too: the other's, whole; Wind its own, its Voice the other's)
            props: vec![("Water", vec![4]), ("Wind", vec![5])],
            // (Swim's its own; Voice's dropped, the other plays its Voice always; Step's at the other's Step)
            always: vec![4, 5, 0],
            param: 7,
            voices: Vec::new(),
        }
    }

    pub(crate) fn shadow() -> U {
        U {
            name: "Shadow",
            local: vec!["Rage", "Speed"],
            calls: vec![C("Step", None, -1), C("Voice", Some(0), -1), C("Voice_A", None, 1), C("Laugh", None, -1)],
            containers: vec![K(0, 2, 2)],
            slots: vec![("AS", vec![("Run", vec![0, 1])]), ("Skl", vec![("Laugh", vec![3])])],
            props: vec![("Rage", vec![3]), ("Water", vec![0])],
            always: vec![1],
            param: 9,
            voices: Vec::new(),
        }
    }

    /// A user's parts as names: its local properties, its calls (key, parent's key, children's keys), its slots'
    /// actions with their triggers' keys, its properties, its always triggers' keys.
    type Seen = (Vec<String>, Vec<(String, String, Vec<String>)>, SeenSlots, Vec<String>, Vec<String>);
    /// A user's slots as names: each its name and its actions (name, triggers' keys).
    type SeenSlots = Vec<(String, Vec<(String, Vec<String>)>)>;

    fn seen(b: &[u8], user: &str) -> Seen {
        let db = Db::read(b).unwrap();
        let u = db.user(user).unwrap().1;
        let key = |i: usize| u.calls[i].key.to_owned();
        let call = |t: &[u8]| key((u64_at(t, 8).unwrap() as usize) / CALL);
        let calls = u
            .calls
            .iter()
            .map(|c| {
                let kids = if c.container {
                    let (f, l) =
                        (i32_at(u.containers, c.param + 4).unwrap(), i32_at(u.containers, c.param + 8).unwrap());
                    (f.max(0)..=l).map(|i| key(i as usize)).collect()
                } else {
                    Vec::new()
                };
                (c.key.to_owned(), if c.parent < 0 { String::new() } else { key(c.parent as usize) }, kids)
            })
            .collect();
        let slots = u
            .slots
            .iter()
            .map(|s| {
                let acts = s
                    .actions
                    .iter()
                    .map(|a| (a.name.to_owned(), a.triggers.iter().map(|t| call(t)).collect()))
                    .collect();
                (s.name.to_owned(), acts)
            })
            .collect();
        (
            u.local.iter().map(|l| l.1.to_owned()).collect(),
            calls,
            slots,
            u.properties
                .iter()
                .map(|p| format!("{}:{}", p.name, p.triggers.iter().map(|t| call(t)).collect::<Vec<_>>().join(",")))
                .collect(),
            u.always.iter().map(|t| call(t)).collect(),
        )
    }

    fn s(v: &[&str]) -> Vec<String> {
        v.iter().map(|x| (*x).to_owned()).collect()
    }

    #[test]
    fn a_set_with_a_fallback_plays_the_others_sounds_and_its_own_where_the_other_has_none() {
        let f = made_up(&[link(), shadow()]);
        let out = fallback(&f, "Hero", "Shadow", &all()).unwrap();
        let (local, calls, slots, props, always) = seen(&out, "Hero");
        assert_eq!(local, s(&["Rage", "Speed", "Water"]));
        let keys: Vec<&str> = calls.iter().map(|c| c.0.as_str()).collect();
        // (the other's calls, then its own whose keys the other lacks, with their children: Step and Voice the other's;
        // Voice_X, a child of its Voice that Land plays straight, its own, now of no container)
        assert_eq!(keys, ["Step", "Voice", "Voice_A", "Laugh", "Climb", "Climb_A", "Climb_B", "Swim", "Voice_X"]);
        assert_eq!(calls[1].2, s(&["Voice_A"]));
        assert_eq!(calls[4].2, s(&["Climb_A", "Climb_B"]));
        assert_eq!(calls[8].1, "");
        assert_eq!((calls[5].1.as_str(), calls[6].1.as_str()), ("Climb", "Climb"));
        // (Run is the other's; Climb and Swim its own, Swim's call its own; Skl the other's slot)
        assert_eq!(
            slots,
            vec![
                (
                    "AS".to_owned(),
                    vec![
                        ("Run".to_owned(), s(&["Step", "Voice"])),
                        ("Climb".to_owned(), s(&["Climb"])),
                        ("Swim".to_owned(), s(&["Swim"])),
                        ("Land".to_owned(), s(&["Voice", "Voice_X"]))
                    ]
                ),
                ("Skl".to_owned(), vec![("Laugh".to_owned(), s(&["Laugh"]))]),
            ]
        );
        assert_eq!(props, s(&["Rage:Laugh", "Water:Step", "Wind:Voice"]));
        assert_eq!(always, s(&["Voice", "Swim", "Step"]));
        // (Land's trigger at the other's Voice, not at its own Voice's old index)
        let db = Db::read(&out).unwrap();
        let u = db.user("Hero").unwrap().1;
        let land = &u.slots[0].actions[3];
        assert_eq!((land.name, land.triggers.len()), ("Land", 2));
        assert_eq!(u64_at(land.triggers[0], 8).unwrap() as usize / CALL, 1);
    }

    /// A set and the one it uses for the rules: its Rolling the other has under another slot, a SideStep of its own
    /// playing Noise and a Step the other has, a Swim of its own alone, a Run both have (its own playing Splash), a
    /// property the other lacks, Grunt a call no trigger plays (the game's code asks for it by key).
    fn rules() -> (Vec<u8>, impl Fn(&OwnSounds) -> Seen) {
        let hero = U {
            name: "Hero",
            calls: vec![
                C("Roll", None, -1),
                C("Noise", None, -1),
                C("Step", None, -1),
                C("Swim", None, -1),
                C("Grunt", None, -1),
                C("Splash", None, -1),
            ],
            slots: vec![
                ("Act", vec![("Rolling", vec![0])]),
                ("Skl", vec![("SideStep", vec![1, 2])]),
                ("AS", vec![("Swim", vec![3]), ("Run", vec![5])]),
            ],
            props: vec![("Water", vec![5])],
            ..U::default()
        };
        let other = U {
            name: "Shadow",
            calls: vec![C("Step", None, -1), C("Whoosh", None, -1)],
            slots: vec![("AS", vec![("Rolling", vec![1]), ("Run", vec![0])])],
            ..U::default()
        };
        let f = made_up(&[hero, other]);
        let g = f.clone();
        (f, move |how: &OwnSounds| seen(&fallback(&g, "Hero", "Shadow", how).unwrap(), "Hero"))
    }

    /// Slots as `seen` gives them: each its name and its actions (name, triggers' keys).
    type Acts<'a> = &'a [(&'a str, &'a [(&'a str, &'a [&'a str])])];

    fn acts(v: Acts<'_>) -> SeenSlots {
        (v.iter())
            .map(|(slot, a)| ((*slot).to_owned(), a.iter().map(|(n, t)| ((*n).to_owned(), s(t))).collect()))
            .collect()
    }

    fn keys(seen: &Seen) -> Vec<String> {
        seen.1.iter().map(|c| c.0.clone()).collect()
    }

    #[test]
    fn by_moves_its_own_sounds_play_only_for_the_moments_the_other_has_none_for() {
        let (_, merged) = rules();
        let m = merged(&OwnSounds::default());
        // (its Rolling silent: the other's AS Rolling sounds that moment; of its SideStep only the Step the other has,
        // as the other's; its Swim its own; its Run the other's)
        assert_eq!(
            m.2,
            acts(&[
                ("AS", &[("Rolling", &["Whoosh"]), ("Run", &["Step"]), ("Swim", &["Swim"])]),
                ("Skl", &[("SideStep", &["Step"])]),
            ])
        );
        assert_eq!(m.3, s(&["Water:Splash"]));
        // (its calls the other lacks kept: Grunt, which the game's code may ask for)
        assert_eq!(keys(&m), s(&["Step", "Whoosh", "Roll", "Noise", "Swim", "Grunt", "Splash"]));
        // (all: every trigger the other lacks by slot and action, both may sound one moment)
        let all = merged(&all());
        assert_eq!(
            all.2,
            acts(&[
                ("AS", &[("Rolling", &["Whoosh"]), ("Run", &["Step"]), ("Swim", &["Swim"])]),
                ("Act", &[("Rolling", &["Roll"])]),
                ("Skl", &[("SideStep", &["Noise", "Step"])]),
            ])
        );
    }

    #[test]
    fn its_own_sounds_kept_or_dropped_by_name_whatever_the_rule() {
        let (_, merged) = rules();
        // (none, Sw* and Splash kept: its Swim, and its Splash beside the other's Run and in its Water; none of its
        // other calls, Grunt neither)
        let how = OwnSounds { own: Own::None, keep: s(&["Sw*", "Splash"]), ..OwnSounds::default() };
        let m = merged(&how);
        assert_eq!(
            m.2,
            acts(&[("AS", &[("Rolling", &["Whoosh"]), ("Run", &["Step", "Splash"]), ("Swim", &["Swim"])])])
        );
        assert_eq!(m.3, s(&["Water:Splash"]));
        assert_eq!(keys(&m), s(&["Step", "Whoosh", "Swim", "Splash"]));
        // (moves, Swim and Gr* dropped: its Swim action goes, with its call, and Grunt's; drop wins over keep)
        let how = OwnSounds { own: Own::Moves, keep: s(&["Swim"]), drop: s(&["Swim", "Gr*"]), ..OwnSounds::default() };
        let m = merged(&how);
        assert_eq!(
            m.2,
            acts(&[("AS", &[("Rolling", &["Whoosh"]), ("Run", &["Step"])]), ("Skl", &[("SideStep", &["Step"])])])
        );
        assert_eq!(keys(&m), s(&["Step", "Whoosh", "Roll", "Noise", "Splash"]));
        // (all, Noise dropped and Roll kept: as all, without Noise; Roll's Rolling its own slot's)
        let how = OwnSounds { own: Own::All, keep: s(&["Roll"]), drop: s(&["Noise"]), ..OwnSounds::default() };
        let m = merged(&how);
        assert_eq!(m.2[2], acts(&[("Skl", &[("SideStep", &["Step"])])])[0]);
        assert_eq!(m.2[1], acts(&[("Act", &[("Rolling", &["Roll"])])])[0]);
        // (a kept name the other set has too, in a moment both sound: its sound once, not twice at once. The other's
        // Run plays Step and Voice, as Hero's does; its Water property plays Step, as Hero's plays Swim; Voice it plays
        // always, as Hero does)
        let f = made_up(&[link(), shadow()]);
        let both = OwnSounds { keep: s(&["Step", "Voice", "Swim"]), ..OwnSounds::default() };
        let out = seen(&fallback(&f, "Hero", "Shadow", &both).unwrap(), "Hero");
        let run = (out.2.iter().flat_map(|s| &s.1)).find(|a| a.0 == "Run").map(|a| a.1.clone());
        assert_eq!(run, Some(s(&["Step", "Voice"])));
        assert_eq!(out.4.iter().filter(|k| *k == "Voice").count(), 1, "{:?}", out.4);
        assert!(out.3.contains(&"Water:Step,Swim".to_owned()), "{:?}", out.3);
        // (a name kept and dropped that the other plays always: not played always by its own trigger either)
        let kd = OwnSounds { keep: s(&["Voice"]), drop: s(&["Voice"]), ..OwnSounds::default() };
        let out = seen(&fallback(&f, "Hero", "Shadow", &kd).unwrap(), "Hero");
        assert_eq!(out.4.iter().filter(|k| *k == "Voice").count(), 1, "the other's own: {:?}", out.4);
        // (a map to a member of one of the other's groups, not one of its own sounds: refused)
        let member = OwnSounds { map: vec![("Swim".into(), "Voice_A".into())], ..OwnSounds::default() };
        let e = fallback(&f, "Hero", "Shadow", &member).unwrap_err();
        assert!(e.contains("Voice_A, which is no sound of the set it uses"), "{e}");
    }

    #[test]
    fn its_own_sounds_mapped_play_the_others_sound_of_that_name_under_their_own_key() {
        // (its Grunt, a call no trigger plays (the game's code asks for it by key), and its Splash, played by its Run
        // and its Water; the other's Yell a random container of two)
        let hero = U {
            name: "Hero",
            calls: vec![C("Roll", None, -1), C("Grunt", None, -1), C("Splash", None, -1), C("Step", None, -1)],
            slots: vec![("AS", vec![("Run", vec![2])])],
            props: vec![("Water", vec![2])],
            ..U::default()
        };
        let other = U {
            name: "Shadow",
            calls: vec![
                C("Step", None, -1),
                C("Whoosh", None, -1),
                C("Yell", Some(0), -1),
                C("Yell_A", None, 2),
                C("Yell_B", None, 2),
            ],
            containers: vec![K(2, 3, 4)],
            slots: vec![("AS", vec![("Run", vec![0])])],
            ..U::default()
        };
        let f = made_up(&[hero, other]);
        let map = |m: &[(&str, &str)]| m.iter().map(|(k, t)| ((*k).to_owned(), (*t).to_owned())).collect();
        let how = OwnSounds {
            map: map(&[("Gr*", "Yell"), ("Splash", "Whoosh"), ("Step", "Whoosh")]),
            ..OwnSounds::default()
        };
        let out = fallback(&f, "Hero", "Shadow", &how).unwrap();
        let (_, calls, slots, props, _) = seen(&out, "Hero");
        // (Grunt a copy of the other's Yell under its own key, with copies of Yell's two as its children; Splash a copy
        // of Whoosh; Step the other's own, which it has itself: nothing mapped; Roll its own)
        let keys: Vec<&str> = calls.iter().map(|c| c.0.as_str()).collect();
        assert_eq!(keys, ["Step", "Whoosh", "Yell", "Yell_A", "Yell_B", "Roll", "Grunt", "Yell_A", "Yell_B", "Splash"]);
        assert_eq!(calls[6].2, s(&["Yell_A", "Yell_B"]));
        assert_eq!((calls[7].1.as_str(), calls[8].1.as_str()), ("Grunt", "Grunt"));
        assert_eq!(calls[2].2, s(&["Yell_A", "Yell_B"]));
        // (its Water, which the other lacks, plays its Splash: now the copy of Whoosh; its Run the other's)
        assert_eq!(props, s(&["Water:Splash"]));
        assert_eq!(slots, acts(&[("AS", &[("Run", &["Step"])])]));
        let db = Db::read(&out).unwrap();
        let u = db.user("Hero").unwrap().1;
        let water = u.properties[0].triggers[0];
        assert_eq!(u64_at(water, 8).unwrap() as usize / CALL, 9);
        // (the copy: the other's asset's parameters, its own key's CRC-32; the containers' ranges each their own run)
        assert_eq!(u.calls[9].raw[0x20..0x28], u.calls[1].raw[0x20..0x28]);
        assert_eq!(u32_at(u.calls[9].raw, 24).unwrap(), crc32(b"Splash"));
        assert_eq!(u32_at(u.calls[6].raw, 24).unwrap(), crc32(b"Grunt"));
        let range = |i: usize| {
            (i32_at(u.containers, u.calls[i].param + 4).unwrap(), i32_at(u.containers, u.calls[i].param + 8).unwrap())
        };
        assert_eq!((range(2), range(6)), ((3, 4), (7, 8)));
        // (the sorted index table finds the copies by their keys)
        let base = usize_of(u64_at(&out, db.offsets_at + 8 * db.user_index("Hero").unwrap()).unwrap()).unwrap();
        let at = base + USER_HEADER + 8 * u.local.len() + 4;
        let sorted: Vec<&str> =
            (0..u.calls.len()).map(|i| u.calls[u16_at(&out, at + 2 * i).unwrap() as usize].key).collect();
        let mut want = sorted.clone();
        want.sort_unstable();
        assert_eq!(sorted, want);
        // (chained: the merged set read again, as another op's used set)
        assert!(fallback(&out, "Shadow", "Hero", &OwnSounds::default()).is_ok());
        // (drop wins: a dropped name is not played, mapped or not; a map to a sound the other lacks is refused)
        let how = OwnSounds { drop: s(&["Grunt"]), map: map(&[("Gr*", "Yell")]), ..OwnSounds::default() };
        let (_, calls, ..) = seen(&fallback(&f, "Hero", "Shadow", &how).unwrap(), "Hero");
        assert!(!calls.iter().any(|c| c.0 == "Grunt"));
        let how = OwnSounds { map: map(&[("Gr*", "Shout")]), ..OwnSounds::default() };
        let e = fallback(&f, "Hero", "Shadow", &how).unwrap_err();
        assert!(e.contains("Shout"), "{e}");
        // (every entry's target is checked, not the first's alone)
        let how = OwnSounds { map: map(&[("Gr*", "Yell"), ("X", "Shout")]), ..OwnSounds::default() };
        let e = fallback(&f, "Hero", "Shadow", &how).unwrap_err();
        assert!(e.contains("Shout"), "{e}");
    }

    #[test]
    fn a_sound_the_other_plays_at_a_moment_is_not_played_again_there_by_its_own_but_its_repeats_are() {
        // (Hero's Run plays its Foot twice (two moments), and Hit; Rolling, under Act, Step; always Breath and Step.
        // Shadow's Run plays Whoosh and Hit, its Rolling under AS Step, always Vo_Breath and Step)
        let hero = U {
            name: "Hero",
            calls: vec![C("Foot", None, -1), C("Hit", None, -1), C("Step", None, -1), C("Breath", None, -1)],
            slots: vec![("AS", vec![("Run", vec![0, 0, 1])]), ("Act", vec![("Rolling", vec![2])])],
            props: vec![("Wet", vec![2, 0])],
            always: vec![3, 2],
            ..U::default()
        };
        let other = U {
            name: "Shadow",
            calls: vec![C("Whoosh", None, -1), C("Vo_Hit", None, -1), C("Step", None, -1), C("Vo_Breath", None, -1)],
            slots: vec![("AS", vec![("Run", vec![0, 1]), ("Rolling", vec![2])])],
            props: vec![("Wet", vec![2])],
            always: vec![3, 2],
            ..U::default()
        };
        let f = made_up(&[hero, other]);
        let map = vec![("Hit".to_owned(), "Vo_Hit".to_owned()), ("Breath".to_owned(), "Vo_Breath".to_owned())];
        let how = OwnSounds { keep: s(&["Foot", "Hit", "Step"]), map, ..OwnSounds::default() };
        let (_, _, slots, props, always) = seen(&fallback(&f, "Hero", "Shadow", &how).unwrap(), "Hero");
        let act = |slot: &str, name: &str| {
            let s = slots.iter().find(|s| s.0 == slot)?;
            s.1.iter().find(|a| a.0 == name).map(|a| a.1.clone())
        };
        // (its Foot twice, beside the other's; Hit, played as the other's Vo_Hit, which Run plays already: not again)
        assert_eq!(act("AS", "Run"), Some(s(&["Whoosh", "Vo_Hit", "Foot", "Foot"])));
        // (its Rolling under Act plays Step, which the other's Rolling (under AS) plays at that moment: none left)
        assert_eq!(act("Act", "Rolling"), None, "{slots:?}");
        // (its Wet property: the other's Step, and its own Foot; its Step not again)
        assert_eq!(props, s(&["Wet:Step,Foot"]));
        // (Breath as Vo_Breath, and Step: both the other plays always already)
        assert_eq!(always, s(&["Vo_Breath", "Step"]));
        // (a map copy of a sound `skip` names plays where the other's own trigger of it, skipped, was: in an action, a
        // property and always)
        let hero = U {
            name: "Hero",
            calls: vec![C("K", None, -1)],
            slots: vec![("AS", vec![("Run", vec![0])])],
            props: vec![("Wet", vec![0])],
            always: vec![0],
            ..U::default()
        };
        let other = U {
            name: "Shadow",
            calls: vec![C("T", None, -1)],
            slots: vec![("AS", vec![("Run", vec![0])])],
            props: vec![("Wet", vec![0])],
            always: vec![0],
            ..U::default()
        };
        let f = made_up(&[hero, other]);
        let map = vec![("K".to_owned(), "T".to_owned())];
        let how = OwnSounds { keep: s(&["K"]), skip: s(&["T"]), map, ..OwnSounds::default() };
        let (_, _, slots, props, always) = seen(&fallback(&f, "Hero", "Shadow", &how).unwrap(), "Hero");
        assert_eq!(slots, vec![("AS".to_owned(), vec![("Run".to_owned(), s(&["K"]))])]);
        assert_eq!(props, s(&["Wet:K"]));
        assert_eq!(always, s(&["K"]));
        // (a second op on that set, the same set used, T not skipped now: K, the first op's copy of T, is T's sound, so
        // not played again where the other's T plays (in Run, kept, and always); T's own triggers back)
        let once = fallback(&f, "Hero", "Shadow", &how).unwrap();
        let again = OwnSounds { keep: s(&["K"]), ..OwnSounds::default() };
        let (_, calls, slots, props, always) = seen(&fallback(&once, "Hero", "Shadow", &again).unwrap(), "Hero");
        assert!(calls.iter().any(|c| c.0 == "K"), "K stays a call, for the game's code asking by name: {calls:?}");
        assert_eq!(slots, vec![("AS".to_owned(), vec![("Run".to_owned(), s(&["T"]))])]);
        assert_eq!(props, s(&["Wet:T"]));
        assert_eq!(always, s(&["T"]));
    }

    #[test]
    fn a_later_op_knows_a_sound_by_what_it_plays_not_by_its_key() {
        let one = |name, key, action| U {
            name,
            calls: vec![C(key, None, -1)],
            slots: vec![("AS", vec![(action, vec![0])])],
            ..U::default()
        };
        let map = |k: &str, t: &str| vec![(k.to_owned(), t.to_owned())];
        let keep_k = OwnSounds { keep: s(&["K"]), ..OwnSounds::default() };
        let action = |b: &[u8], user: &str, name: &str| {
            let slots = seen(b, user).2;
            slots.iter().flat_map(|s| &s.1).find(|a| a.0 == name).map(|a| a.1.clone()).unwrap_or_default()
        };
        // (Hero's K a copy of Shadow's T; the Villain's K a sound of its own, its Climb playing Shadow's T. Hero's kept
        // Climb plays the Villain's K then, which is not T: beside it)
        let villain = U {
            name: "Villain",
            calls: vec![C("T", None, -1), C("K", None, -1)],
            slots: vec![("AS", vec![("Climb", vec![0])])],
            ..U::default()
        };
        let f = made_up(&[one("Hero", "K", "Climb"), one("Shadow", "T", "Run"), villain]);
        let f = fallback(&f, "Villain", "Shadow", &OwnSounds::default()).unwrap();
        let to_t = OwnSounds { map: map("K", "T"), ..OwnSounds::default() };
        let f = fallback(&f, "Hero", "Shadow", &to_t).unwrap();
        assert_eq!(action(&f, "Villain", "Climb"), s(&["T"]));
        assert_eq!(action(&fallback(&f, "Hero", "Villain", &keep_k).unwrap(), "Hero", "Climb"), s(&["T", "K"]));
        // (Hero's set holds T and K, one sound, its Run playing K; the Villain uses it twice: K once)
        let f = made_up(&[one("Hero", "K", "Run"), one("Shadow", "T", "Run"), one("Villain", "V", "Climb")]);
        let how = OwnSounds { keep: s(&["K"]), skip: s(&["T"]), map: map("K", "T"), ..OwnSounds::default() };
        let f = fallback(&f, "Hero", "Shadow", &how).unwrap();
        let f = fallback(&f, "Villain", "Hero", &OwnSounds::default()).unwrap();
        assert_eq!(action(&fallback(&f, "Villain", "Hero", &keep_k).unwrap(), "Villain", "Run"), s(&["K"]));
        // (K a copy of a group: that group's sound, its copied members at other places, but not that of a group alike
        // in all but its members)
        let shadow = U {
            name: "Shadow",
            calls: vec![
                C("Yell", Some(0), -1),
                C("Yell_A", None, 0),
                C("Yell_B", None, 0),
                C("Moan", Some(0x10), -1),
                C("Moan_A", None, 3),
                C("Moan_B", None, 3),
            ],
            containers: vec![K(1, 1, 2), K(1, 4, 5)],
            slots: vec![("AS", vec![("Run", vec![0]), ("Climb", vec![3])])],
            ..U::default()
        };
        let hero = U { slots: vec![("AS", vec![("Run", vec![0]), ("Climb", vec![0])])], ..one("Hero", "K", "Run") };
        let f = made_up(&[hero, shadow]);
        let how = OwnSounds { skip: s(&["Yell"]), map: map("K", "Yell"), ..how };
        let f = fallback(&f, "Hero", "Shadow", &how).unwrap();
        assert_eq!(action(&f, "Hero", "Run"), s(&["K"]));
        let f = fallback(&f, "Hero", "Shadow", &keep_k).unwrap();
        assert_eq!(action(&f, "Hero", "Run"), s(&["Yell"]));
        assert_eq!(action(&f, "Hero", "Climb"), s(&["Moan", "K"]));
        // (and of a group nested deep)
        let deep = 40;
        let mut calls: Vec<C> =
            (0..deep).map(|i| C(if i == 0 { "Deep" } else { "D" }, Some(0x10 * i), i as i32 - 1)).collect();
        calls.push(C("D", None, deep as i32 - 1));
        let shadow = U {
            name: "Shadow",
            calls,
            containers: (1..=deep as i32).map(|i| K(1, i, i)).collect(),
            slots: vec![("AS", vec![("Run", vec![0])])],
            ..U::default()
        };
        let f = made_up(&[one("Hero", "K", "Run"), shadow]);
        let how = OwnSounds { skip: s(&["Deep"]), map: map("K", "Deep"), ..how };
        let f = fallback(&f, "Hero", "Shadow", &how).unwrap();
        assert_eq!(action(&f, "Hero", "Run"), s(&["K"]));
        assert_eq!(action(&fallback(&f, "Hero", "Shadow", &keep_k).unwrap(), "Hero", "Run"), s(&["Deep"]));
    }

    #[test]
    fn containers_in_loops_or_sharing_children_are_numbered_once_each() {
        // (two containers alike, each holding both: a loop, like no other)
        let looped = U {
            name: "Loop",
            calls: vec![C("A", Some(0), -1), C("B", Some(0x10), -1), C("S", None, -1), C("S", None, -1)],
            containers: vec![K(1, 0, 1), K(1, 0, 1)],
            ..U::default()
        };
        // (layers of two containers, each holding both of the next: by each child's bytes, 2^16 times the last's)
        let layers = 16;
        let mut calls = Vec::new();
        let mut containers = Vec::new();
        for i in 0..layers {
            for x in 0..2 {
                calls.push(C("L", Some(0x10 * (2 * i + x)), -1));
                containers.push(K(1, 2 * i as i32 + 2, 2 * i as i32 + 3));
            }
        }
        calls.extend((0..2 * layers + 2).map(|_| C("S", None, -1)));
        let deep = U { name: "Deep", calls, containers, ..U::default() };
        let f = made_up(&[looped, deep]);
        let db = Db::read(&f).unwrap();
        let mut ids = SoundIds::default();
        let l = sounds(&db.user("Loop").unwrap().1, 0..4, &mut ids).unwrap();
        assert_ne!(l[0], l[1]);
        assert!(ids.next < 16, "a loop is followed once: {}", ids.next);
        // (one that holds itself, and one in a loop with a container of another type: two sounds)
        let rings = U {
            name: "Rings",
            calls: vec![C("A", Some(0), -1), C("B", Some(0x10), -1), C("C", Some(0x20), -1)],
            containers: vec![K(1, 0, 0), K(2, 2, 2), K(1, 1, 1)],
            ..U::default()
        };
        let r = sounds(&Db::read(&made_up(&[rings])).unwrap().user("Rings").unwrap().1, 0..3, &mut ids).unwrap();
        assert_ne!(r[0], r[2]);
        let u = db.user("Deep").unwrap().1;
        let d = sounds(&u, 0..u.calls.len(), &mut ids).unwrap();
        assert!((0..layers as usize).all(|i| d[2 * i] == d[2 * i + 1]), "a layer's two are one sound: {d:?}");
        assert_ne!(d[0], d[2]);
        assert!(ids.ids.keys().map(Vec::len).sum::<usize>() < 0x80 * u.calls.len());
        // (three chains of containers as deep as a damaged file's may be, the first two to one sound, the third to
        // another)
        let (mut calls, mut containers) = (Vec::new(), Vec::new());
        let long = 20_000;
        for x in 0..3 {
            for i in 0..long {
                calls.push(C("L", Some(0x10 * containers.len() as u64), -1));
                let next = if i + 1 < long { x * long + i + 1 } else { 3 * long + x / 2 };
                containers.push(K(1, next, next));
            }
        }
        calls.extend([C("S", None, -1), C("S", None, -1)]);
        let f = made_up(&[U { name: "Long", calls, containers, ..U::default() }]);
        let u = Db::read(&f).unwrap().user("Long").unwrap().1;
        let d = sounds(&u, 0..u.calls.len(), &mut SoundIds::default()).unwrap();
        assert_eq!(d[0], d[long as usize]);
        assert_ne!(d[0], d[2 * long as usize]);
    }

    #[test]
    fn its_own_voice_lines_left_out_by_voices_theirs_but_those_kept_or_mapped() {
        // (its voice lines: Grunt (by key, and always), Yell's two, Pant (its Climb's), Mixed's Mix_V (beside an
        // effect), Hurt (its Climb's too), Huff, Roar (a key the other has); Hush a container of none)
        let hero = U {
            name: "Hero",
            calls: vec![
                C("Step", None, -1),
                C("Grunt", None, -1),
                C("Yell", Some(0), -1),
                C("Yell_A", None, 2),
                C("Yell_B", None, 2),
                C("Climb", None, -1),
                C("Pant", None, -1),
                C("Mixed", Some(0x10), -1),
                C("Mix_V", None, 7),
                C("Mix_E", None, 7),
                C("Hurt", None, -1),
                C("Huff", None, -1),
                C("Roar", None, -1),
                C("Hush", Some(0x20), -1),
            ],
            containers: vec![K(1, 3, 4), K(1, 8, 9), K(1, -1, -1)],
            slots: vec![("AS", vec![("Climb", vec![5, 6, 10])])],
            always: vec![1, 0],
            voices: vec!["Grunt", "Yell_A", "Yell_B", "Pant", "Mix_V", "Hurt", "Huff", "Roar"],
            ..U::default()
        };
        let other = U {
            name: "Shadow",
            calls: vec![C("Ouch", None, -1), C("Roar", None, -1), C("Thud", None, -1)],
            slots: vec![("AS", vec![("Run", vec![2])])],
            voices: vec!["Ouch", "Roar"],
            ..U::default()
        };
        let f = made_up(&[hero, other]);
        // (a voice line: an asset in a group of voices (its group the second of its parameters), a container all of
        // whose children are; not one of none, nor one beside an effect)
        let db = Db::read(&f).unwrap();
        let voiced = db.user("Hero").unwrap().1.voiced(&db).unwrap();
        let want = [false, true, true, true, true, false, true, false, true, false, true, true, true, false];
        assert_eq!(voiced, want);
        assert_eq!(db.user("Shadow").unwrap().1.voiced(&db).unwrap(), [true, true, false]);
        // (a group that is no name (its word of another type than a name's, the same value): no voice line)
        let mut other_type = f.clone();
        let grunt = db.groups.as_ref().unwrap().0 + db.user("Hero").unwrap().1.calls[1].param + 8 + 4 + 3;
        assert_eq!(other_type[grunt], 1, "the group word's type byte");
        other_type[grunt] = 2;
        let o = Db::read(&other_type).unwrap();
        let v = o.user("Hero").unwrap().1.voiced(&o).unwrap();
        assert_eq!((v[1], v[3]), (false, true), "Grunt no voice line now, Yell_A still one");
        let map = vec![("Hurt".to_owned(), "Ouch".to_owned())];
        let how = OwnSounds { voices: Voices::Theirs, keep: s(&["Huff", "Yell"]), map, ..OwnSounds::default() };
        let out = fallback(&f, "Hero", "Shadow", &how).unwrap();
        let (_, calls, slots, _, always) = seen(&out, "Hero");
        // (its effects as the rule says, Huff and Yell kept, Hurt the other's Ouch under its key; Grunt, Pant and
        // Yell's like left out; Roar the other's)
        let keys: Vec<&str> = calls.iter().map(|c| c.0.as_str()).collect();
        let want = [
            "Ouch", "Roar", "Thud", "Step", "Yell", "Yell_A", "Yell_B", "Climb", "Mixed", "Mix_V", "Mix_E", "Huff",
            "Hush", "Hurt",
        ];
        assert_eq!(keys, want);
        let climb = |slots: &SeenSlots| {
            (slots.iter().flat_map(|s| &s.1)).find(|a| a.0 == "Climb").map(|a| a.1.clone()).unwrap_or_default()
        };
        // (its Climb, which the other lacks: its own step, and Hurt, played as the other's Ouch; not Pant)
        assert_eq!(climb(&slots), s(&["Climb", "Hurt"]));
        assert_eq!(always, s(&["Step"]));
        // (its own voices, the default: Grunt and Pant play, by key, always and in its Climb)
        let how = OwnSounds { voices: Voices::Own, ..how };
        let (_, calls, slots, _, always) = seen(&fallback(&f, "Hero", "Shadow", &how).unwrap(), "Hero");
        assert!(calls.iter().any(|c| c.0 == "Grunt") && calls.iter().any(|c| c.0 == "Pant"));
        assert_eq!(climb(&slots), s(&["Climb", "Pant", "Hurt"]));
        assert_eq!(always, s(&["Grunt", "Step"]));
        // (a file whose parameter definitions name no group: "theirs" cannot tell a voice line, and says so; nor can it
        // when the definitions do not fit the file, which a merge without it never reads)
        let plain = made_up(&[link(), shadow()]);
        let theirs = OwnSounds { voices: Voices::Theirs, ..OwnSounds::default() };
        let e = fallback(&plain, "Hero", "Shadow", &theirs).unwrap_err();
        assert!(e.contains("no group (GroupName)"), "{e}");
        let mut bad = f.clone();
        let params_at = align(align(HEADER + 4 * 2, 8) + 8 * 2, 8);
        put_u32(&mut bad, params_at + 8, 65);
        assert!(fallback(&bad, "Hero", "Shadow", &OwnSounds::default()).is_ok());
        let e = fallback(&bad, "Hero", "Shadow", &theirs).unwrap_err();
        assert!(e.contains("parameter definitions do not fit"), "{e}");
    }

    #[test]
    fn options_meet_as_the_docs_say_first_map_entry_drop_over_keep_and_a_group_kept_whole() {
        let f = made_up(&[link(), shadow()]);
        let calls = |how: &OwnSounds| seen(&fallback(&f, "Hero", "Shadow", how).unwrap(), "Hero").1;
        let kids = |cs: &[(String, String, Vec<String>)], k: &str| cs.iter().find(|c| c.0 == k).map(|c| c.2.clone());
        // (the first map entry that takes a name: Swim as the other's Laugh (no children), not its Voice)
        let map = |m: &[(&str, &str)]| m.iter().map(|(a, b)| ((*a).to_owned(), (*b).to_owned())).collect::<Vec<_>>();
        let first = OwnSounds { map: map(&[("Swim", "Laugh"), ("S*", "Voice")]), ..OwnSounds::default() };
        assert_eq!(kids(&calls(&first), "Swim"), Some(Vec::new()));
        let other = OwnSounds { map: map(&[("S*", "Voice"), ("Swim", "Laugh")]), ..OwnSounds::default() };
        assert_eq!(kids(&calls(&other), "Swim"), Some(s(&["Voice_A"])));
        // (a name both kept and dropped is dropped: not played always either)
        let always = |how: &OwnSounds| seen(&fallback(&f, "Hero", "Shadow", how).unwrap(), "Hero").4;
        assert!(always(&OwnSounds::default()).contains(&"Swim".to_owned()));
        let both = OwnSounds { keep: s(&["Swim"]), drop: s(&["Swim"]), ..OwnSounds::default() };
        assert!(!always(&both).contains(&"Swim".to_owned()), "{:?}", always(&both));
        // (a group kept is kept whole: its range here, which a crafted file makes hold a top-level sound, Grunt, beside
        // its own child Bad. A drop of Bad leaves it in the group; a map of Grunt leaves Grunt its own, once, so the
        // group's range stays one run and the key is not twice in the set)
        let hero = U {
            name: "Hero",
            calls: vec![C("Grp", Some(0), -1), C("Grunt", None, -1), C("Bad", None, 0)],
            containers: vec![K(1, 1, 2)],
            slots: vec![("AS", vec![("Hop", vec![0])])],
            param: 7,
            ..U::default()
        };
        let other = U { name: "Shadow", calls: vec![C("Ouch", None, -1)], param: 9, ..U::default() };
        let g = made_up(&[hero, other]);
        let keys = |how: &OwnSounds| -> Vec<String> {
            seen(&fallback(&g, "Hero", "Shadow", how).unwrap(), "Hero").1.into_iter().map(|c| c.0).collect()
        };
        let all = s(&["Ouch", "Grp", "Grunt", "Bad"]);
        assert_eq!(keys(&OwnSounds::default()), all);
        assert_eq!(keys(&OwnSounds { drop: s(&["Bad"]), ..OwnSounds::default() }), all);
        let grunt = OwnSounds { map: map(&[("Grunt", "Ouch")]), ..OwnSounds::default() };
        assert_eq!(keys(&grunt), all);
    }

    #[test]
    fn the_others_sounds_skipped_play_from_no_trigger_but_stay_for_the_game_s_code() {
        // (skipped: the other's Laugh (its Laugh action's, its Rage's), its Voice (its Run's, always; and the Voice its
        // Land plays), its Step (its Run's, its Water's, and its always Step played at the other's))
        let f = made_up(&[link(), shadow()]);
        let base = seen(&fallback(&f, "Hero", "Shadow", &OwnSounds::default()).unwrap(), "Hero");
        let how = OwnSounds { skip: s(&["Laugh", "Vo*", "Step"]), ..OwnSounds::default() };
        let out = seen(&fallback(&f, "Hero", "Shadow", &how).unwrap(), "Hero");
        let gone = |k: &String| matches!(k.as_str(), "Laugh" | "Voice" | "Step");
        let less = |l: &[String]| l.iter().filter(|k| !gone(k)).cloned().collect::<Vec<_>>();
        // (every trigger as without it, but those of the skipped sounds; each such was there: the case is not empty)
        let acts = |x: &Seen| -> Vec<(String, Vec<String>)> { x.2.iter().flat_map(|s| s.1.clone()).collect() };
        let (was, now) = (acts(&base), acts(&out));
        // (an action left with no trigger is gone: the other's Run (Step and Voice) and Laugh; the game's file has none
        // of no trigger. Its own Land played the other's Voice alone ("moves": that set sounds the moment), its own
        // Voice_X held back; the other's skipped, Land plays its own)
        let want: Vec<(String, Vec<String>)> = (was.iter())
            .map(|(a, t)| (a.clone(), if a == "Land" { vec!["Voice_X".to_owned()] } else { less(t) }))
            .filter(|(_, t)| !t.is_empty())
            .collect();
        assert_eq!(was.iter().find(|a| a.0 == "Land").map(|a| a.1.clone()), Some(vec!["Voice".to_owned()]));
        assert_eq!(now, want);
        // (as when its own drops the shared sound: Land again plays its own)
        let dropped = OwnSounds { drop: s(&["Voice"]), ..OwnSounds::default() };
        let d = seen(&fallback(&f, "Hero", "Shadow", &dropped).unwrap(), "Hero");
        assert!(acts(&d).contains(&("Land".to_owned(), vec!["Voice_X".to_owned()])), "{:?}", acts(&d));
        // (and a slot left with no action: the other's Skl, only Laugh's)
        assert!(base.2.iter().any(|s| s.0 == "Skl") && !out.2.iter().any(|s| s.0 == "Skl"), "{:?}", out.2);
        for a in ["Laugh", "Run", "Land"] {
            assert!(was.iter().any(|(n, t)| n == a && t.iter().any(gone)), "{a}: {was:?}");
        }
        let props = |x: &Seen| -> Vec<String> {
            (x.3.iter())
                .map(|p| {
                    let (n, t) = p.split_once(':').unwrap_or((p, ""));
                    let t: Vec<String> = t.split(',').filter(|k| !k.is_empty()).map(str::to_owned).collect();
                    format!("{n}:{}", less(&t).join(","))
                })
                .collect()
        };
        // (a property left with no trigger is gone too: the other's Rage and Water, its own Wind)
        let want: Vec<String> = props(&base).into_iter().filter(|p| !p.ends_with(':')).collect();
        assert_eq!(out.3, want);
        assert!(base.3.iter().any(|p| p.contains("Laugh")) && base.3.iter().any(|p| p.contains("Step")));
        assert_eq!(out.4, less(&base.4));
        assert!(base.4.iter().filter(|k| gone(k)).count() >= 2, "{:?}", base.4);
        // (the calls stay, the game's code finding them by key; and its own Voice_X, which its Land plays now)
        let mut calls = base.1.clone();
        calls.push(("Voice_X".to_owned(), String::new(), Vec::new()));
        assert_eq!(out.1, calls);
    }

    #[test]
    fn the_new_user_keeps_its_own_parameters_and_the_game_finds_its_calls_by_key() {
        let f = made_up(&[link(), shadow()]);
        let out = fallback(&f, "Hero", "Shadow", &all()).unwrap();
        let db = Db::read(&out).unwrap();
        let u = db.user("Hero").unwrap().1;
        assert_eq!(u.params, 7u32.to_le_bytes());
        // (the sorted index table: each call by its key's bytes)
        let base = usize_of(u64_at(&out, db.offsets_at + 8 * db.user_index("Hero").unwrap()).unwrap()).unwrap();
        let at = base + USER_HEADER + 8 * u.local.len() + 4;
        let idx: Vec<usize> = (0..u.calls.len()).map(|i| u16_at(&out, at + 2 * i).unwrap() as usize).collect();
        let keys: Vec<&str> = idx.iter().map(|&i| u.calls[i].key).collect();
        let mut want = keys.clone();
        want.sort_unstable();
        assert_eq!(keys, want);
        // (assets counted again, containers -1, GUIDs all different)
        let assets: Vec<i16> = u.calls.iter().map(|c| u16_at(c.raw, 8).unwrap() as i16).collect();
        assert_eq!(assets, [0, -1, 1, 2, -1, 3, 4, 5, 6]);
        // (the header's counts of assets and of random containers: Climb's the one random, the other's Voice not)
        assert_eq!((u32_at(u.header, 0xc).unwrap(), u32_at(u.header, 0x10).unwrap()), (7, 1));
        // (the two sets' GUIDs overlap in the file: the new user's calls each have their own, its triggers likewise)
        let guids: HashSet<u32> = u.calls.iter().map(|c| u32_at(c.raw, 20).unwrap()).collect();
        assert_eq!(guids.len(), u.calls.len());
        let triggers: Vec<&[u8]> = u
            .slots
            .iter()
            .flat_map(|s| s.actions.iter().flat_map(|a| a.triggers.iter().copied()))
            .chain(u.properties.iter().flat_map(|p| p.triggers.iter().copied()))
            .chain(u.always.iter().copied())
            .collect();
        let tguids: HashSet<u32> = triggers.iter().map(|t| u32_at(t, 0).unwrap()).collect();
        assert_eq!(tguids.len(), triggers.len());
    }

    #[test]
    fn nothing_else_of_the_file_moves_but_the_tables_after_the_users() {
        let f = made_up(&[link(), shadow()]);
        let out = fallback(&f, "Hero", "Shadow", &all()).unwrap();
        let (a, b) = (Db::read(&f).unwrap(), Db::read(&out).unwrap());
        let grow = out.len() - f.len();
        assert_eq!((b.size, b.conditions, b.names), (a.size + grow, a.conditions + grow, a.names + grow));
        assert_eq!(out[b.conditions..], f[a.conditions..]);
        assert_eq!(seen(&out, "Shadow"), seen(&f, "Shadow"));
        // (the users' hashes kept, every other user's offset kept, the old user left where it was)
        assert_eq!(out[HEADER..a.offsets_at], f[HEADER..a.offsets_at]);
        let hero = a.user_index("Hero").unwrap();
        for i in (0..a.users).filter(|&i| i != hero) {
            assert_eq!(u64_at(&out, a.offsets_at + 8 * i), u64_at(&f, a.offsets_at + 8 * i));
        }
        assert_eq!(u64_at(&out, a.offsets_at + 8 * hero).unwrap() as usize, a.conditions);
        assert_eq!(out[a.offsets_at + 8 * a.users..a.conditions], f[a.offsets_at + 8 * a.users..a.conditions]);
    }

    #[test]
    fn two_fallbacks_chain_and_a_set_of_its_own_or_none_fails() {
        let third = U { name: "Third", calls: vec![C("Swim", None, -1)], ..U::default() };
        let f = made_up(&[link(), shadow(), third]);
        let once = fallback(&f, "Hero", "Shadow", &all()).unwrap();
        let twice = fallback(&once, "Hero", "Third", &all()).unwrap();
        let keys: Vec<String> = seen(&twice, "Hero").1.into_iter().map(|c| c.0).collect();
        // (Third's Swim, then the first merge's calls but its Swim)
        assert_eq!(keys, s(&["Swim", "Step", "Voice", "Voice_A", "Laugh", "Climb", "Climb_A", "Climb_B", "Voice_X"]));
        // (the first merge's Swim triggers now at Third's, its always trigger's too)
        let (_, _, slots, props, always) = seen(&twice, "Hero");
        let acts: Vec<(String, Vec<String>)> = slots.into_iter().flat_map(|s| s.1).collect();
        let want: Vec<(String, Vec<String>)> = [
            ("Run", &["Step", "Voice"][..]),
            ("Climb", &["Climb"]),
            ("Swim", &["Swim"]),
            ("Land", &["Voice", "Voice_X"]),
            ("Laugh", &["Laugh"]),
        ]
        .iter()
        .map(|(a, t)| ((*a).to_owned(), s(t)))
        .collect();
        assert_eq!(acts, want);
        assert_eq!(props, s(&["Rage:Laugh", "Water:Step", "Wind:Voice"]));
        // (the first merge's always Swim at Third's Swim, which Third plays always never)
        assert_eq!(always, s(&["Voice", "Swim", "Step"]));
        let u = Db::read(&twice).unwrap().user("Hero").unwrap().1;
        let swim = &u.slots[0].actions[2];
        assert_eq!((swim.name, u64_at(swim.triggers[0], 8).unwrap() as usize / CALL), ("Swim", 0));
        assert!(fallback(&f, "Hero", "Hero", &all()).unwrap_err().contains("its own"));
        assert!(fallback(&f, "Hero", "Nobody", &all()).unwrap_err().contains("no set Nobody"));
        assert!(fallback(b"XLNK", "Hero", "Shadow", &all()).is_err());
    }

    #[test]
    fn a_child_of_a_replaced_container_is_kept_only_for_a_trigger_that_is_written() {
        // (Run, which the other set has too, plays Voice_X in place of Land: Run is the other's, so Voice_X is not
        // kept)
        let mut hero = link();
        hero.slots = vec![("AS", vec![("Climb", vec![1]), ("Run", vec![0, 6]), ("Swim", vec![4]), ("Land", vec![5])])];
        let out = fallback(&made_up(&[hero, shadow()]), "Hero", "Shadow", &all()).unwrap();
        let keys: Vec<String> = seen(&out, "Hero").1.into_iter().map(|c| c.0).collect();
        assert!(!keys.iter().any(|k| k == "Voice_X"), "{keys:?}");
        // (its own always sound of Voice's child Voice_A, which the other plays always itself: the other's alone, and
        // Voice_A, which no action of its own plays, not kept)
        let mut hero = link();
        hero.calls[6] = C("Voice_A", None, 5);
        hero.slots = vec![("AS", vec![("Run", vec![0, 5]), ("Land", vec![5])])];
        hero.always = vec![6];
        let mut other = shadow();
        other.always = vec![2];
        let out = fallback(&made_up(&[hero, other]), "Hero", "Shadow", &all()).unwrap();
        let (_, calls, _, _, always) = seen(&out, "Hero");
        assert_eq!(always, s(&["Voice_A"]));
        assert_eq!(calls.iter().filter(|c| c.0 == "Voice_A").count(), 1, "{calls:?}");
        // (Land playing Voice_A too keeps its own Voice_A, and still the always sound is the other's alone, at the
        // other's call)
        let mut hero = link();
        hero.calls[6] = C("Voice_A", None, 5);
        hero.slots = vec![("AS", vec![("Run", vec![0, 5]), ("Land", vec![5, 6])])];
        hero.always = vec![6];
        let mut other = shadow();
        other.always = vec![2];
        let out = fallback(&made_up(&[hero, other]), "Hero", "Shadow", &all()).unwrap();
        let (_, calls, _, _, always) = seen(&out, "Hero");
        assert_eq!(calls.iter().filter(|c| c.0 == "Voice_A").count(), 2, "{calls:?}");
        assert_eq!(always, s(&["Voice_A"]));
        let db = Db::read(&out).unwrap();
        let u = db.user("Hero").unwrap().1;
        assert_eq!(u64_at(u.always[0], 8).unwrap() as usize / CALL, 2, "the other's Voice_A");
    }

    #[test]
    fn a_kept_containers_range_keeps_a_call_whose_parent_is_another() {
        // (Grp's range holds A, its child, and B, whose parent is Laugh: Laugh is the other's, B kept by the range)
        let hero = U {
            name: "Hero",
            local: vec![],
            calls: vec![C("Laugh", None, -1), C("Grp", Some(0), -1), C("A", None, 1), C("B", None, 0)],
            containers: vec![K(0, 2, 3)],
            slots: vec![("AS", vec![("Grp", vec![1])])],
            props: vec![],
            always: vec![],
            param: 7,
            voices: Vec::new(),
        };
        let out = fallback(&made_up(&[hero, shadow()]), "Hero", "Shadow", &all()).unwrap();
        let calls = seen(&out, "Hero").1;
        let at = |k: &str| calls.iter().position(|c| c.0 == k).unwrap();
        assert_eq!((at("A"), at("B")), (at("Grp") + 1, at("Grp") + 2), "{calls:?}");
        // (the ranges of a user's containers adding up to more than its calls: refused)
        let wide = U {
            name: "Hero",
            local: vec![],
            calls: vec![C("Grp", Some(0), -1), C("Two", Some(0x20), -1), C("A", None, 0)],
            containers: vec![K(0, 1, 2), K(0, 1, 2)],
            slots: vec![],
            props: vec![],
            always: vec![],
            param: 7,
            voices: Vec::new(),
        };
        let err = fallback(&made_up(&[wide, shadow()]), "Hero", "Shadow", &all()).unwrap_err();
        assert!(err.contains("add up to more than its calls"), "{err}");
    }

    #[test]
    fn a_damaged_file_is_refused_not_read_past() {
        let f = made_up(&[link(), shadow()]);
        for cut in [0x10, 0x60, f.len() / 2, f.len() - 1] {
            let mut g = f[..cut].to_vec();
            if g.len() >= 8 {
                put_u32(&mut g, 4, cut as u32);
            }
            let _ = fallback(&g, "Hero", "Shadow", &all());
        }
        let mut g = f.clone();
        put_u32(&mut g, 8, 0x24);
        assert!(fallback(&g, "Hero", "Shadow", &all()).unwrap_err().contains("version 0x24"));
        // (a set's offset so large that adding to it wraps, and one inside the header)
        let db = Db::read(&f).unwrap();
        let hero = db.offsets_at + 8 * db.user_index("Hero").unwrap();
        for off in [u64::MAX - 8, u64::MAX, 0x10] {
            let mut g = f.clone();
            put_u64(&mut g, hero, off);
            assert!(fallback(&g, "Hero", "Shadow", &all()).unwrap_err().contains("outside the users"), "{off:#x}");
        }
        // (a shared table the header puts after the users: a layout the new user would move)
        let mut g = f.clone();
        put_u64(&mut g, 0x40, db.conditions as u64);
        assert!(fallback(&g, "Hero", "Shadow", &all()).unwrap_err().contains("after the users"));
        // (every action's triggers the whole trigger table: ranges that overlap, refused before they are read)
        let base = usize_of(u64_at(&f, hero).unwrap()).unwrap();
        let trig = base + usize_of(u64_at(&f, base + 0x30).unwrap()).unwrap();
        let (slots, actions, triggers) = (
            u32_at(&f, base + 8 + 12).unwrap(),
            u32_at(&f, base + 8 + 16).unwrap(),
            u32_at(&f, base + 8 + 20).unwrap(),
        );
        let mut g = f.clone();
        for a in 0..actions as usize {
            let at = trig + SLOT * slots as usize + ACTION * a;
            put_u16(&mut g, at + 8, 0);
            put_u32(&mut g, at + 12, triggers - 1);
        }
        assert!(fallback(&g, "Hero", "Shadow", &all()).unwrap_err().contains("overlap"));
        // (each of Shadow's two slots all its actions, and each of Hero's properties all its property triggers)
        let other = db.offsets_at + 8 * db.user_index("Shadow").unwrap();
        let s_base = usize_of(u64_at(&f, other).unwrap()).unwrap();
        let s_trig = s_base + usize_of(u64_at(&f, s_base + 0x30).unwrap()).unwrap();
        let (s_slots, s_actions) = (u32_at(&f, s_base + 8 + 12).unwrap(), u32_at(&f, s_base + 8 + 16).unwrap());
        assert_eq!((s_slots, s_actions), (2, 2));
        let mut g = f.clone();
        for k in 0..s_slots as usize {
            put_u16(&mut g, s_trig + SLOT * k + 8, 0);
            put_u16(&mut g, s_trig + SLOT * k + 10, s_actions as u16 - 1);
        }
        assert!(fallback(&g, "Hero", "Shadow", &all()).unwrap_err().contains("overlap"), "slots");
        let (props, ptrig) = (u32_at(&f, base + 8 + 24).unwrap(), u32_at(&f, base + 8 + 28).unwrap());
        let props_at = trig + SLOT * slots as usize + ACTION * actions as usize + ACTION_TRIGGER * triggers as usize;
        let mut g = f.clone();
        for k in 0..props as usize {
            put_u32(&mut g, props_at + PROPERTY * k + 12, 0);
            put_u32(&mut g, props_at + PROPERTY * k + 16, ptrig - 1);
        }
        assert!(fallback(&g, "Hero", "Shadow", &all()).unwrap_err().contains("overlap"), "properties");
        // (a container whose last child is past the calls)
        let u = db.user("Hero").unwrap().1;
        let climb = u.containers.as_ptr() as usize - f.as_ptr() as usize;
        let mut g = f.clone();
        put_u32(&mut g, climb + 8, 100);
        assert!(fallback(&g, "Hero", "Shadow", &all()).unwrap_err().contains("past its calls"));
        // (any one byte of the file at 0xff, then at 0x80: refused or merged, never a panic or a read past it; and so
        // for a file of sound groups, its voice lines read and a map copying a container)
        for at in 0..f.len() {
            for v in [0xff, 0x80] {
                let mut g = f.clone();
                g[at] = v;
                let _ = fallback(&g, "Hero", "Shadow", &all());
            }
        }
        let mut hero = link();
        hero.voices = vec!["Climb_A", "Voice_X"];
        let mut other = shadow();
        other.voices = vec!["Voice_A"];
        let f = made_up(&[hero, other]);
        let map = vec![("Swim".to_owned(), "Voice".to_owned())];
        let how = OwnSounds { voices: Voices::Theirs, keep: s(&["Climb"]), skip: s(&["Laugh"]), map, ..all() };
        assert!(fallback(&f, "Hero", "Shadow", &how).is_ok());
        for at in 0..f.len() {
            for v in [0xff, 0x80] {
                let mut g = f.clone();
                g[at] = v;
                let _ = fallback(&g, "Hero", "Shadow", &how);
            }
        }
    }

    /// The merge on the player's own sound links, for a check by hand (nothing of it leaves the PC):
    /// `XLINK_MERGE_IN=<decompressed bslnk> XLINK_MERGE_OUT=<file> XLINK_MERGE_SETS=<user>:<uses>`.
    #[test]
    #[ignore = "reads the player's own game file"]
    fn merge_the_players_own_file() {
        let (Ok(i), Ok(o), Ok(sets)) =
            (std::env::var("XLINK_MERGE_IN"), std::env::var("XLINK_MERGE_OUT"), std::env::var("XLINK_MERGE_SETS"))
        else {
            return;
        };
        let (user, uses) = sets.split_once(':').unwrap();
        let b = std::fs::read(i).unwrap();
        // (the merge's time too, the best of 20 (`--nocapture` shows it))
        let mut best = u128::MAX;
        for _ in 0..20 {
            let t = std::time::Instant::now();
            std::hint::black_box(fallback(&b, user, uses, &OwnSounds::default()).unwrap());
            best = best.min(t.elapsed().as_micros());
        }
        eprintln!("fallback: {best} us, best of 20");
        let out = fallback(&b, user, uses, &OwnSounds::default()).unwrap();
        std::fs::write(o, &out).unwrap();
    }
}
