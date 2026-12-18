//! `content.read`'s reader (`api::services::host::ContentReader`, ported from `host/modapi/content_read.c`'s reader
//! thread): the game's data as the mods left it, read from the file the RomFS serves (a mod's layer's, else the
//! game's own), decompressed, and kept for the session.
//!
//! The service names and checks every argument and calls this on its own reader thread; here a request finds its
//! file, reads it once (a table indexed by key, a text archive's message files read as asked), and answers with the
//! value's JSON text.
//!
//! - **Rows**: `RSDB/<table>.Product.<n>.rstbl.byml.zs`, the highest `<n>` served: the game's tables and those the
//!   mods' layers add (a new table, or a newer version of one), found as the content stage's ordered reads find them.
//! - **Texts**: `Mals/<code>.Product.<n>.sarc.zs`, the archive of the language asked (the game's own when none is).
//!   An actor's name is the label `<actor>_Name` in the pouch's, the enemies' or the people's message file, else that
//!   of the actor its ActorInfo row names for its name (`ActorName`); a map's place name is its name's label (its
//!   tails `_MQ`, `_Alternative`, `_Child`, `_Adult` taken off) in `LocationMsg/Location.msbt`, else the label of the
//!   `Banc/` folder its files are in.
//! - **Components**: the actor's pack (`Pack/Actor/<actor>.pack.zs`), the component resolved and made a document.
//! - **Items**: the item's pack's ActorParam (`ActorNameRef`, the actor its name is under) and PouchContent
//!   (`BundleActor`), its `_Name` in `ActorMsg/PouchContent.msbt`, and whether `UI/Tex/Icon/<actor>.bntx.zs` is served.
//! - **Placements**: the map's `Dynamic` and `Static` files, each in the first `Banc/` folder that has it (the game's
//!   folders and those only a mod's layer has), never kept. The answer is sent in parts of about
//!   [`PART_BYTES`](api::services::host::PART_BYTES) ([`ContentReader::read_parts`]), as the C delivered it: the
//!   service's thread waits while the mods have not taken what was sent, and the read stops when its promise is let
//!   go.
//! - **Map frames**: the map screen's places and captures (`content::read::MAP_MENU_FILE`, `MAP_CAPTURE_FILE`, not
//!   compressed, read at each call) and the size of the map's picture (`UI/CustomTex/Map/Field/<picture>.bntx.zs`);
//!   a dungeon's floors are the pictures the game serves (`UI/CustomTex/Map/Dungeon/<dungeon>_<floor>_...`), their
//!   heights, places and rooms the dungeons' maps file's that has the map's page (`content::read::MAP_PARAM_FILES`:
//!   the normal quest's, else Master Quest's, read at each call). A Master Quest map no place names has its normal
//!   quest's map's place, picture and capture.
//! - **Map pages**: a page of the maps files (`content::read::MAP_PARAM_FILES`, the first that has it, read at each
//!   call), with the map screen's place and capture of it and the dungeon its map's game parameters name
//!   (`Banc/GameBancParam/`, `Scene/Component/DungeonParam/`, not compressed); and the list of every page, each with
//!   its file, place and capture (`api::services::served::map_pages`).
//!
//! A table's file, a map's placements and a page of the maps file are found and read as `api::services::served`
//! does it, which the content stage's ordered reads share (`read.*Sync`).
//!
//! The cache keeps every file read, [`CACHE_BYTES`] at most (the least recently used let go past it); a file that
//! cannot be read is told once and read as null until another table of the mods' files is live (a dev mode's
//! reload), as the C did for the session.

use std::collections::BTreeMap;
use std::sync::Mutex;

use api::disk::Disk;
use api::error::ErrorClass;
use api::services::host::{ContentReader, PART_BYTES, PartSink, PartStop, ReadJob};
use api::services::served::{self, Served};
use content::read::{PartEnd, PlacementQuery, Table, Texts};

/// The bytes the cache keeps, at most (`MODREAD_CACHE`).
pub const CACHE_BYTES: usize = 64 << 20;
/// A file's decoded bytes, at most (`MODREAD_FILE`).
pub const FILE_MAX: usize = 64 << 20;
/// The place names' message file.
const LOCATION_FILE: &str = "LocationMsg/Location.msbt";
/// The message files an actor's name is looked for in, in order.
const NAME_FILES: [&str; 3] = ["ActorMsg/PouchContent.msbt", "ActorMsg/Enemy.msbt", "ActorMsg/Npc.msbt"];

/// What a cached file was read as.
enum Kept {
    Table(Table),
    Texts(Texts),
    Pack(Vec<u8>),
    /// It could not be read: null for the session.
    Failed,
}

struct Entry {
    kept: Kept,
    bytes: usize,
    used: u64,
}

#[derive(Default)]
struct Cache {
    files: BTreeMap<String, Entry>,
    tick: u64,
    /// `RSDB/` as served and `Mals/` of the RomFS, listed the first time.
    tables: Option<Vec<String>>,
    archives: Option<Vec<String>>,
    /// The count of tables the mods' layers had made live when the files were read (`Layers::published`: never
    /// back to an earlier value, as their fingerprint comes back when a table comes and goes).
    layers: Option<u64>,
}

impl Cache {
    /// What is kept, read under the table the layers made live `now`: all of it let go when another is live (a dev
    /// mode's reload made another table live), the files and the reads that failed alike, so a
    /// read answers what is served now, as `content.read.version` says.
    fn follow(&mut self, now: u64) {
        if self.layers == Some(now) {
            return;
        }
        if self.layers.is_some() && !self.files.is_empty() {
            host_sys::log::info(
                "mods: content.read: another table of the mods' files is live: the files read are read again",
            );
        }
        self.files.clear();
        self.tables = None;
        self.archives = None;
        self.layers = Some(now);
    }
}

/// What a file is read as.
#[derive(Clone, Copy, PartialEq, Eq)]
enum As {
    Table,
    Texts,
    Pack,
}

/// The reader over the RomFS the game is served.
#[derive(Default)]
pub struct RomfsReader {
    cache: Mutex<Cache>,
}

type Failure = (ErrorClass, String);

fn warn(text: &str) {
    host_sys::log::warn(&format!("mods: content.read: {text}"));
}

/// A RomFS file as the game is served it, decompressed: a mod's layer's when one has it, else the game's.
fn read_served(rel: &str) -> Option<Vec<u8>> {
    match content::layers::LAYERS.file(rel) {
        Some(path) => crate::host::zs_read_file(&path, FILE_MAX),
        None => host_sys::romfs::read_zs(rel, FILE_MAX),
    }
}

/// A file the RomFS serves as it is, not compressed (the map screen's `.bgyml`), at most [`FILE_MAX`] bytes.
fn read_served_raw(rel: &str) -> Option<Vec<u8>> {
    match content::layers::LAYERS.file(rel) {
        Some(path) => api::disk::OsDisk.read(&path, FILE_MAX).ok(),
        None => host_sys::romfs::read(rel, FILE_MAX),
    }
}

/// Whether the RomFS serves a file at `rel` (a layer's, or the game's own).
fn served_exists(rel: &str) -> bool {
    content::layers::LAYERS.file(rel).is_some() || host_sys::romfs::stat(rel).is_some()
}

/// The files of the RomFS folder `dir` ending in `tail`, as `<dir>/<name>`.
fn listing(dir: &str, tail: &str) -> Vec<String> {
    host_sys::romfs::list(dir)
        .unwrap_or_default()
        .into_iter()
        .filter(|e| !e.is_dir && e.name.ends_with(tail))
        .map(|e| format!("{dir}/{}", e.name))
        .collect()
}

pub use api::services::served::file_of;

/// A map's name without its tails (`_MQ`, `_Alternative`, then `_Child` or `_Adult`): its place name's label.
#[must_use]
pub fn place_stem(map: &str) -> &str {
    let strip = |m: &str, tail: &str| -> Option<usize> {
        (m.len() > tail.len() && m.ends_with(tail)).then(|| m.len() - tail.len())
    };
    let mut s = map;
    for tail in ["_MQ", "_Alternative"] {
        if let Some(n) = strip(s, tail) {
            s = &s[..n];
        }
    }
    match strip(s, "_Child").or_else(|| strip(s, "_Adult")) {
        Some(n) => &s[..n],
        None => s,
    }
}

/// A RomFS folder as the layers serve it: the game's own entries, then those only a mod's layer has (of two spellings,
/// the first). `None` when neither has it.
fn served_folder(dir: &str) -> Option<Vec<(String, bool)>> {
    let mut out: Option<Vec<(String, bool)>> =
        host_sys::romfs::list(dir).map(|own| own.into_iter().map(|e| (e.name, e.is_dir)).collect());
    for e in content::layers::LAYERS.dir_extras(dir, None) {
        let out = out.get_or_insert_with(Vec::new);
        if !out.iter().any(|(n, _)| n.eq_ignore_ascii_case(&e.name)) {
            out.push((e.name, e.is_dir));
        }
    }
    out
}

/// The RomFS as the layers serve it, for what `content.read` shares with the content stage's reads
/// (`api::services::served`).
struct Layered;

impl Served for Layered {
    fn file(&self, rel: &str) -> Option<std::rc::Rc<Vec<u8>>> {
        let data = if content::plan::is_zs(rel) { read_served(rel) } else { read_served_raw(rel) };
        data.map(std::rc::Rc::new)
    }
    fn exists(&self, rel: &str) -> bool {
        served_exists(rel)
    }
    fn folder(&self, dir: &str) -> Option<Vec<(String, bool)>> {
        served_folder(dir)
    }
}

fn json_text(text: Option<String>) -> Option<String> {
    text.map(|t| content::read::json_string(t.as_bytes()))
}

impl RomfsReader {
    /// The cache, as the layers serve now ([`Cache::follow`]).
    fn lock(&self) -> std::sync::MutexGuard<'_, Cache> {
        let now = content::layers::LAYERS.published();
        let mut c = self.cache.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        c.follow(now);
        c
    }

    /// The archive of a language (`None`: the game's own), its file.
    fn archive(&self, language: Option<&str>) -> Result<String, Failure> {
        let lang = language.map_or_else(crate::host::game_language, str::to_owned);
        let mut c = self.lock();
        let archives = c.archives.get_or_insert_with(|| listing("Mals", ".sarc.zs"));
        content::read::archive_code(&lang).and_then(|code| file_of(archives, code)).map(str::to_owned).ok_or_else(|| {
            let shown: String = lang.chars().take(40).collect();
            (
                ErrorClass::Argument,
                format!("no text archive of the language \"{shown}\" in this game (an archive's code such as USen, or a language such as en-GB)"),
            )
        })
    }

    /// `rel` read as `how`, kept; `f` given what it is. `None` when it cannot be read (told once).
    fn with<R>(&self, rel: &str, how: As, f: impl FnOnce(&mut Kept) -> R) -> Option<R> {
        let mut c = self.lock();
        c.tick += 1;
        let tick = c.tick;
        if !c.files.contains_key(rel) {
            let t0 = host_sys::time::now_ns();
            let kept = match read_served(rel) {
                None => Err("it cannot be read or decompressed".to_owned()),
                Some(data) => match how {
                    As::Pack => Ok(Kept::Pack(data)),
                    As::Texts => Texts::new(data).map(Kept::Texts).map_err(|e| e.to_string()),
                    As::Table => Table::new(data).map(Kept::Table).map_err(|e| e.to_string()),
                },
            };
            let (kept, bytes) = match kept {
                Ok(k) => {
                    let bytes = match &k {
                        Kept::Table(t) => t.bytes(),
                        Kept::Texts(t) => t.bytes(),
                        Kept::Pack(p) => p.len(),
                        Kept::Failed => 0,
                    };
                    host_sys::log::info(&format!(
                        "mods: content.read: {rel} read ({} KiB{}, {:.1} ms)",
                        bytes >> 10,
                        if how == As::Table { ", its rows indexed" } else { "" },
                        (host_sys::time::now_ns() - t0) as f64 / 1e6
                    ));
                    (k, bytes)
                }
                Err(why) => {
                    warn(&format!("{rel}: {why} (its reads are null until the mods' files are made live again)"));
                    (Kept::Failed, 0)
                }
            };
            // (a table made live while it read: what it read may be of either, so it answers this read and is not
            // kept, never served later as the table's it began under)
            if c.layers != Some(content::layers::LAYERS.published()) {
                let mut kept = kept;
                return (!matches!(kept, Kept::Failed)).then(|| f(&mut kept));
            }
            c.files.insert(rel.to_owned(), Entry { kept, bytes, used: tick });
            // (past the cache's bytes: the least recently used let go, read again when asked)
            loop {
                let total: usize = c.files.values().map(|e| e.bytes).sum();
                if total <= CACHE_BYTES {
                    break;
                }
                let Some(old) = c
                    .files
                    .iter()
                    .filter(|(k, e)| *k != rel && e.bytes > 0)
                    .min_by_key(|(_, e)| e.used)
                    .map(|(k, _)| k.clone())
                else {
                    break;
                };
                c.files.remove(&old);
            }
        }
        let e = c.files.get_mut(rel)?;
        e.used = tick;
        if matches!(e.kept, Kept::Failed) {
            return None;
        }
        Some(f(&mut e.kept))
    }

    fn text_in(&self, archive: &str, file: &str, label: &str, tags: bool) -> Option<String> {
        self.with(archive, As::Texts, |k| match k {
            Kept::Texts(t) => t.text(file, label, tags).unwrap_or_else(|e| {
                warn(&format!("{archive}'s {file}: {e}"));
                None
            }),
            _ => None,
        })
        .flatten()
    }

    /// The file of `table` the reader reads (the RomFS's, or a mod layer's over it).
    fn table_file(&self, table: &str) -> Result<String, Failure> {
        let mut c = self.lock();
        let tables = c.tables.get_or_insert_with(|| served::table_files(&Layered));
        served::table_file(tables, table)
    }

    fn row(&self, table: &str, key: &str) -> Result<Option<String>, Failure> {
        let rel = self.table_file(table)?;
        Ok(self
            .with(&rel, As::Table, |k| match k {
                Kept::Table(t) => t.row(key.as_bytes()).unwrap_or_else(|e| {
                    let key: String = key.chars().take(80).collect();
                    warn(&format!("{rel}'s row {key}: {e}"));
                    None
                }),
                _ => None,
            })
            .flatten())
    }

    fn map_name(&self, archive: &str, map: &str, tags: bool) -> Option<String> {
        let stem = place_stem(map);
        if !stem.is_empty()
            && let Some(t) = self.text_in(archive, LOCATION_FILE, stem, tags)
        {
            return Some(t);
        }
        // (the folder its Dynamic or Static file is in: a boss's room is in its place's)
        match served::banc_folders(&Layered) {
            Ok(folders) => {
                let b = folders.iter().find(|b| {
                    ["Dynamic", "Static"].iter().any(|l| served_exists(&format!("Banc/{b}/{map}_{l}.bcett.byml.zs")))
                })?;
                self.text_in(archive, LOCATION_FILE, b, tags)
            }
            Err(why) => {
                warn(&format!("map {map}'s place name: {why}"));
                None
            }
        }
    }

    fn component(&self, actor: &str, name: &str) -> Option<String> {
        let rel = format!("Pack/Actor/{actor}.pack.zs");
        self.with(&rel, As::Pack, |k| {
            let Kept::Pack(p) = k else { return None };
            let (doc, _) = content::pack::component(p, actor, name).ok()?;
            let bytes = doc.write().map_err(|e| warn(&format!("{actor}'s {name}: {e}"))).ok()?;
            content::read::doc_json(&bytes).map_err(|e| warn(&format!("{actor}'s {name}: {e}"))).ok()
        })
        .flatten()
    }

    /// The actor an actor's ActorInfo row names for its name (`ActorName`), when another. `None` when it names none
    /// or itself, or it has no row (no table, no row of it). The field alone is read, so a row too large to read whole
    /// still names it.
    fn named_as(&self, actor: &str) -> Option<String> {
        let rel = self.table_file("ActorInfo").ok()?;
        let named = self
            .with(&rel, As::Table, |k| match k {
                Kept::Table(t) => t.row_string(actor.as_bytes(), b"ActorName"),
                _ => None,
            })
            .flatten()?;
        (named != actor).then_some(named)
    }

    /// What the game shows of an item (`content.read.item`): its pack's name actor (`ActorNameRef`, when another)
    /// and bundle, its `_Name` in the pouch's message file under that actor (else its own), and the first of the two
    /// whose icon the RomFS serves. `None` when it has no pack.
    fn item(&self, archive: &str, actor: &str) -> Option<String> {
        let rel = format!("Pack/Actor/{actor}.pack.zs");
        let (alias, bundle) = self
            .with(&rel, As::Pack, |k| {
                let Kept::Pack(p) = k else { return None };
                let alias = content::pack::actor_param_string(p, actor, "ActorNameRef").filter(|a| a != actor);
                Some((alias, content::pack::bundle_actors(p, actor)))
            })
            .flatten()?;
        let named = |a: &str| self.text_in(archive, NAME_FILES[0], &format!("{a}_Name"), false);
        let name = alias.as_deref().and_then(named).or_else(|| named(actor));
        let icon = [Some(actor), alias.as_deref()]
            .into_iter()
            .flatten()
            .find(|a| served_exists(&content::read::item_icon_file(a)));
        Some(content::read::item_json(name.as_deref(), icon, alias.as_deref(), &bundle))
    }

    /// What a map's picture on the map screen shows of the world: the map screen's two files (served as they are,
    /// not compressed, read at each call: a few KiB), the picture's size from its BNTX and the part the map is drawn on
    /// from its pixels (`content::read::drawn_part`); a dungeon's floors from the pictures the game serves
    /// (`content::read::dungeon_floors`), their heights, places and rooms from the dungeons' maps file (decompressed at
    /// each call, `content::read::floor_params`), its size and drawn part from its whole's picture, else its first
    /// floor's. Null when no place names the map, it has no picture of its own, or the game serves no file of that
    /// picture.
    fn map_frame(map: &str) -> Result<Option<String>, Failure> {
        let host = |m: String| (ErrorClass::Host, m);
        let read = |rel: &str| read_served_raw(rel).ok_or_else(|| host(format!("{rel}: it cannot be read")));
        let (menu, capture) = (read(content::read::MAP_MENU_FILE)?, read(content::read::MAP_CAPTURE_FILE)?);
        let frame =
            content::read::map_frame(&menu, &capture, map).map_err(|e| host(format!("map {map}'s frame: {e}")))?;
        let Some(frame) = frame else { return Ok(None) };
        let file = |name: &str| content::read::map_picture_files(name).into_iter().find(|rel| served_exists(rel));
        let (all, mut floors) = if frame.dungeon {
            content::read::dungeon_floors(&frame.picture, |n| file(n).is_some())
        } else {
            (None, Vec::new())
        };
        if frame.dungeon {
            // (from the maps file that has the map's page, a Master Quest map's from Master Quest's; without one,
            //  floors of no height, places or rooms)
            match served::map_param_file(&Layered, map) {
                Ok(Some((rel, b))) => {
                    if let Err(e) = content::read::floor_params(&b, map, &mut floors) {
                        warn(&format!("{rel}: {e}"));
                    }
                }
                Ok(None) => {}
                Err((_, why)) => warn(&why),
            }
        }
        let sized = if frame.dungeon {
            let first = floors.iter().flat_map(|f| [f.back.as_deref(), f.main.as_deref()]).flatten().next();
            all.as_deref().or(first)
        } else {
            Some(frame.picture.as_str())
        };
        let Some(rel) = sized.and_then(file) else { return Ok(None) };
        let b = read_served(&rel).ok_or_else(|| host(format!("{rel}: it cannot be read or decompressed")))?;
        let (t, px) = crate::textures::map_picture_now(&b)
            .ok_or_else(|| host(format!("{rel}: it holds no picture Longshot reads")))?;
        // (where the map is drawn on it: all of it when its pixels are not to be had now)
        let drawn = px.and_then(|px| content::read::drawn_part(t.width, t.height, &px));
        frame
            .json(t.width, t.height, drawn, all.as_deref(), &floors)
            .map(Some)
            .ok_or_else(|| host(format!("{rel}: its picture has no pixels")))
    }
}

/// One part sent: `members` (comma-separated) as an array. `false`: its promise is gone, the read stops.
fn send(out: &mut dyn PartSink, members: &str, last: bool) -> Result<bool, Failure> {
    match out.part(&format!("[{members}]"), last) {
        Ok(()) => Ok(true),
        Err(PartStop::Gone) => Ok(false),
        Err(PartStop::Refused(why)) => Err((ErrorClass::Host, why)),
    }
}

impl RomfsReader {
    /// A map's placements in parts of about [`PART_BYTES`]: each part's members are whole placements, and one part
    /// waits for the next before it is sent, so the last can say it is. `Ok(false)`: the map has no placements file.
    fn placements_parts(
        map: &str,
        param: Option<&str>,
        actor: Option<&str>,
        out: &mut dyn PartSink,
    ) -> Result<bool, Failure> {
        let host = |m: String| (ErrorClass::Host, m);
        let files = served::map_files(&Layered, map)?;
        if files.is_empty() {
            return Ok(false);
        }
        let t0 = host_sys::time::now_ns();
        let (mut buf, mut count, mut total, mut parts) = (String::new(), 0usize, 0usize, 0usize);
        let mut ready: Option<String> = None;
        for (layer, rel) in &files {
            let data = read_served(rel).ok_or_else(|| host(format!("{rel}: it cannot be read or decompressed")))?;
            let q = PlacementQuery { layer, file: Some(rel), param, actor, whole: false };
            let mut next = 0u32;
            loop {
                let end = content::read::placements_part(&data, &q, &mut next, PART_BYTES, &mut buf, &mut count)
                    .map_err(|e| match e {
                        content::read::ReadError::PlacementTooLarge => (
                            ErrorClass::Limit,
                            format!(
                                "map {map}: a placement of {rel} is over {} KiB as JSON",
                                content::read::JSON >> 10
                            ),
                        ),
                        e => host(format!("{rel}: {e}")),
                    })?;
                if buf.len() >= PART_BYTES || matches!(end, PartEnd::Full) {
                    // (a full part, or one the next placement would take past a value's bytes: the one before it
                    // sent, this one held for the next)
                    if let Some(r) = ready.take() {
                        parts += 1;
                        if !send(out, &r, false)? {
                            return Ok(true);
                        }
                    }
                    ready = Some(std::mem::take(&mut buf));
                    total += count;
                    count = 0;
                }
                if matches!(end, PartEnd::Done) {
                    break;
                }
            }
        }
        total += count;
        if let Some(r) = ready {
            parts += 1;
            if buf.is_empty() {
                send(out, &r, true)?;
            } else if send(out, &r, false)? {
                parts += 1;
                send(out, &buf, true)?;
            }
        } else {
            parts += 1;
            send(out, &buf, true)?;
        }
        host_sys::log::info(&format!(
            "mods: content.read: map {map}: {total} placements in {parts} parts ({:.1} ms)",
            (host_sys::time::now_ns() - t0) as f64 / 1e6
        ));
        Ok(true)
    }
}

impl ContentReader for RomfsReader {
    fn has_row(&self, table: &str, key: &str) -> Option<bool> {
        let rel = {
            let mut c = self.lock();
            let tables = c.tables.get_or_insert_with(|| served::table_files(&Layered));
            served::table_file(tables, table).ok()?
        };
        // (a file that could not be read is null for its reads: not known here)
        self.with(&rel, As::Table, |k| match k {
            Kept::Table(t) => Some(t.has(key.as_bytes())),
            _ => None,
        })
        .flatten()
    }

    fn read(&self, job: &ReadJob) -> Result<Option<String>, (ErrorClass, String)> {
        match job {
            ReadJob::Row { table, key } => self.row(table, key),
            ReadJob::Text { language, file, label, tags } => {
                let archive = self.archive(language.as_deref())?;
                Ok(json_text(self.text_in(&archive, file, label, *tags)))
            }
            ReadJob::ActorName { language, actor, tags } => {
                let archive = self.archive(language.as_deref())?;
                let named =
                    |a: &str| NAME_FILES.iter().find_map(|f| self.text_in(&archive, f, &format!("{a}_Name"), *tags));
                Ok(json_text(named(actor).or_else(|| self.named_as(actor).as_deref().and_then(named))))
            }
            ReadJob::Item { language, actor } => {
                let archive = self.archive(language.as_deref())?;
                Ok(self.item(&archive, actor))
            }
            ReadJob::MapName { language, map, tags } => {
                let archive = self.archive(language.as_deref())?;
                Ok(json_text(self.map_name(&archive, map, *tags)))
            }
            ReadJob::Component { actor, name } => Ok(self.component(actor, name)),
            ReadJob::Placements { map, param, actor, whole } => {
                served::placements(&Layered, map, param.as_deref(), actor.as_deref(), *whole)
            }
            ReadJob::MapFrame { map } => Self::map_frame(map),
            ReadJob::MapParam { page } => served::map_param(&Layered, page),
            ReadJob::MapPages => served::map_pages(&Layered),
        }
    }

    fn read_parts(&self, job: &ReadJob, out: &mut dyn PartSink) -> Option<Result<bool, Failure>> {
        // (a whole read is one answer: the catalogue's, never streamed)
        let ReadJob::Placements { map, param, actor, whole: false } = job else { return None };
        Some(Self::placements_parts(map, param.as_deref(), actor.as_deref(), out))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn what_was_read_is_let_go_when_the_mods_files_change() {
        let mut c = Cache::default();
        c.follow(1);
        c.files.insert("Pack/Actor/A.pack.zs".into(), Entry { kept: Kept::Pack(vec![1]), bytes: 1, used: 0 });
        c.files.insert("Pack/Actor/B.pack.zs".into(), Entry { kept: Kept::Failed, bytes: 0, used: 0 });
        c.archives = Some(vec!["Mals/USen.Product.100.sarc.zs".into()]);
        c.follow(1);
        assert_eq!(c.files.len(), 2, "the same layers: kept");
        c.follow(2);
        assert!(c.files.is_empty() && c.archives.is_none(), "a file and a failure alike read again");
    }

    /// A table only a mod's layer adds, and a newer version of a game's table a layer ships, are read by name, as the
    /// content stage's `rowSync` reads them (`api::loader::tests`' `a_table_a_mod_above_adds_is_read_by_both_readers`).
    #[test]
    fn a_table_a_mods_layer_adds_is_read() {
        use content::byml::{Dict, Document, Node};
        let table = |rows: &[&str]| {
            let rows = rows
                .iter()
                .map(|r| {
                    let mut d = Dict::new();
                    d.insert("__RowId", Node::string(r));
                    Node::Dict(d)
                })
                .collect();
            Document { big_endian: false, version: 7, root: Some(Node::Array(rows)) }.write().unwrap()
        };
        host_sys::fake::reset();
        host_sys::fake::put_romfs("RSDB/ActorInfo.Product.100.rstbl.byml.zs", &table(&["Enemy_Octorok"]));
        let dir = std::env::temp_dir().join(format!("longshot-reader-tables-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let mut b = content::layers::LAYERS.builder();
        for (rel, rows) in [
            ("RSDB/ModTable.Product.100.rstbl.byml.zs", &["Mod_Row"][..]),
            ("RSDB/ActorInfo.Product.110.rstbl.byml.zs", &["Enemy_Octorok", "Enemy_Keese"][..]),
        ] {
            let file = dir.join(rel.rsplit('/').next().unwrap());
            let bytes = table(rows);
            std::fs::write(&file, &bytes).unwrap();
            b.add(&content::layers::key(rel), &file, rel, bytes.len() as u64, 1, false, 1);
        }
        b.publish();
        let r = RomfsReader::default();
        let row = |table: &str, key: &str| r.read(&ReadJob::Row { table: table.into(), key: key.into() }).unwrap();
        assert!(row("ModTable", "Mod_Row").is_some(), "a table only the layer has");
        assert!(row("ActorInfo", "Enemy_Keese").is_some(), "the layer's newer version");
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// `has_row` answers "none" only from a table it read: a table whose file cannot be read reads as null for
    /// `content.read`, but is not known here, so the item service never drops a grant for it.
    #[test]
    fn a_row_is_none_only_in_a_table_that_was_read() {
        use content::byml::{Dict, Document, Node};
        let mut d = Dict::new();
        d.insert("__RowId", Node::string("Item_Bomb"));
        let good = Document { big_endian: false, version: 7, root: Some(Node::Array(vec![Node::Dict(d)])) };
        host_sys::fake::reset();
        host_sys::fake::put_romfs("RSDB/PouchActorInfo.Product.100.rstbl.byml.zs", &good.write().unwrap());
        host_sys::fake::put_romfs("RSDB/BrokenInfo.Product.100.rstbl.byml.zs", b"no table");
        let r = RomfsReader::default();
        assert_eq!(r.has_row("PouchActorInfo", "Item_Bomb"), Some(true));
        assert_eq!(r.has_row("PouchActorInfo", "Item_NoSuchThing"), Some(false));
        let row = r.read(&ReadJob::Row { table: "BrokenInfo".into(), key: "Item_Bomb".into() });
        assert_eq!(row, Ok(None), "content.read: null for a table it cannot read");
        assert_eq!(r.has_row("BrokenInfo", "Item_Bomb"), None, "not known: never none");
        assert_eq!(r.has_row("NoSuchInfo", "Item_Bomb"), None, "no such table");
    }

    /// An actor with no name of its own is named as the game names it: as the actor its ActorInfo row names
    /// (`ActorName`: an adult as the child it was).
    #[test]
    fn an_actor_with_no_name_of_its_own_is_named_as_its_row_says() {
        use content::byml::{Dict, Document, Node};
        let row = |id: &str, name: Option<&str>| {
            let mut d = Dict::new();
            d.insert("__RowId", Node::string(id));
            if let Some(n) = name {
                d.insert("ActorName", Node::string(n));
            }
            Node::Dict(d)
        };
        let mut rows = vec![
            row("Npc_Test_Adult", Some("Npc_Test_Child")),
            row("Npc_Test_Child", Some("Npc_Test_Child")),
            row("Npc_Test_Own", Some("Npc_Test_Child")),
            row("Npc_Own", None),
        ];
        // (a row too large to read whole, by a field of its own: its ActorName still read)
        let mut big = Dict::new();
        big.insert("__RowId", Node::string("Npc_Test_Big"));
        big.insert("ActorName", Node::string("Npc_Test_Child"));
        big.insert("Notes", Node::string(&"x".repeat(content::read::JSON + 1)));
        rows.push(Node::Dict(big));
        let table = Document { big_endian: false, version: 7, root: Some(Node::Array(rows)) }.write().unwrap();
        let mut npc = content::text::Msbt::new(content::text::Encoding::Utf16);
        npc.set("Npc_Test_Child_Name", "Tester", content::text::Tags::game()).unwrap();
        npc.set("Npc_Test_Own_Name", "Own", content::text::Tags::game()).unwrap();
        npc.set("Npc_Own_Name", "Owner", content::text::Tags::game()).unwrap();
        let npc = npc.write().unwrap();
        host_sys::fake::reset();
        // (111: above the ActorInfo 110 that a_table_a_mods_layer_adds_is_read's layer may leave published)
        host_sys::fake::put_romfs("RSDB/ActorInfo.Product.111.rstbl.byml.zs", &table);
        host_sys::fake::put_romfs(
            "Mals/USen.Product.100.sarc.zs",
            &content::sarc::build(&[("ActorMsg/Npc.msbt", npc.as_slice())]).unwrap(),
        );
        let r = RomfsReader::default();
        let name = |actor: &str| {
            r.read(&ReadJob::ActorName { language: Some("USen".into()), actor: actor.into(), tags: false }).unwrap()
        };
        assert_eq!(name("Npc_Test_Adult").as_deref(), Some("\"Tester\""), "the child's name");
        assert_eq!(name("Npc_Test_Child").as_deref(), Some("\"Tester\""));
        assert_eq!(name("Npc_Test_Own").as_deref(), Some("\"Own\""), "its own name first");
        assert_eq!(name("Npc_Own").as_deref(), Some("\"Owner\""), "a row that names none: its own");
        assert_eq!(name("Npc_Test_Big").as_deref(), Some("\"Tester\""), "a row past the JSON limit");
        assert_eq!(name("Npc_NoRow"), None);
    }

    #[test]
    fn a_maps_tails_are_taken_off_for_its_place_name() {
        assert_eq!(place_stem("KokiriForest_Child"), "KokiriForest");
        assert_eq!(place_stem("ForestTemple_MQ"), "ForestTemple");
        assert_eq!(place_stem("DekuTree_MQ_Alternative"), "DekuTree_MQ", "each tail once, in its order");
        assert_eq!(place_stem("_Child"), "_Child", "never the whole name");
    }
}
