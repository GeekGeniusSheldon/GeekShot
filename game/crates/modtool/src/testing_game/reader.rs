//! The fake game's reader of its data, `content.read` (`api::services::host::ContentReader`, as the game's
//! `longshot-game::reader` is): the game's data is the test's (`game.contentData(...)`: tables by name, texts by an
//! archive's code, the actors' components, the maps' place folders), with the mods' layers over it as the game serves
//! them (the content stage's text archives: a mod's own texts read as the game's). What the game's reader decodes from
//! files is given here as the test wrote it; the answers are made as the game's are (a text plain or with its tags,
//! an actor's name the label `<actor>_Name` of the same message files, else that of the actor its ActorInfo row
//! names, the same errors in the same words), and within the game's limits: a map's placements are sent in parts as
//! the game's reader sends them (no whole answer passes a value's 256 KiB, so a map of any size is answered whole), a
//! placement, a row, a component or a map page past 256 KiB as JSON is what the game makes of it. It is the fake
//! game's own pictures too (`ItemIcons`): the map pictures and map icons the test's data names, made up.

use std::collections::BTreeMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, PoisonError};

use api::error::ErrorClass;
use api::services::host::{ContentReader, ItemIcons, PART_BYTES, PartSink, PartStop, ReadJob};
use serde_json::Value as J;

use super::layered::Layered;

/// The message files an actor's name is looked for in, in order (the game's reader's).
const NAME_FILES: [&str; 3] = ["ActorMsg/PouchContent.msbt", "ActorMsg/Enemy.msbt", "ActorMsg/Npc.msbt"];
/// The place names' message file.
const LOCATION_FILE: &str = "LocationMsg/Location.msbt";

/// A map's name without its tails (`_MQ`, `_Alternative`, then `_Child` or `_Adult`): its place name's label, as
/// `longshot-game::reader::place_stem` takes it (`SunkenPeak_Adult` is labelled `SunkenPeak`).
fn place_stem(map: &str) -> &str {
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

/// The texts of one archive: by message file, then label, each written as `content.text` takes a text.
type Archive = BTreeMap<String, BTreeMap<String, String>>;

#[derive(Default)]
struct Data {
    /// The test's (`contentData`).
    tables: BTreeMap<String, Vec<J>>,
    texts: BTreeMap<String, Archive>,
    components: BTreeMap<String, BTreeMap<String, J>>,
    placements: BTreeMap<String, Vec<J>>,
    maps: BTreeMap<String, String>,
    /// What `read.mapFrame` answers, by map (`mapFrames`); each frame's `picture` a picture `<Image map>` shows.
    map_frames: BTreeMap<String, J>,
    /// What `read.mapParam` answers, by page (`mapParams`): the maps file's pages.
    map_params: BTreeMap<String, J>,
    /// The map icons `<Icon mapIcon>` shows (`mapIcons`).
    map_icons: Vec<String>,
    /// What the game's packs say of its items, by actor (`items`: `{ alias?, bundle?, icon? }`; an actor not there
    /// has no pack).
    items: BTreeMap<String, J>,
    language: Option<String>,
    /// The content stage's texts (its outputs' `patches/texts-<code>-<n>.json`), over the game's.
    staged: BTreeMap<String, Archive>,
    /// The content stage's outputs (`game.content.outputs`), for its other layers.
    outputs: J,
    /// Its rows, changed placements and packs over the test's data, made once at the first read after either changed.
    layered: Option<Layered>,
}

impl Data {
    /// The layers over the test's data, as the game's merge makes them (`layered`).
    fn layered(&mut self) -> &Layered {
        self.layered.get_or_insert_with(|| Layered::of(&self.outputs, &self.tables, &self.placements, &self.components))
    }
}

/// The reader, its data shared with the fake game's members.
#[derive(Default)]
pub struct FakeReader {
    data: Mutex<Data>,
    /// Counts the changes of its data (`contentData`, the content stage's outputs): `ContentReader::revision`.
    revision: AtomicU64,
}

fn obj_map<T>(v: &J, f: impl Fn(&J) -> Option<T>) -> BTreeMap<String, T> {
    v.as_object().map_or_else(BTreeMap::new, |o| o.iter().filter_map(|(k, v)| Some((k.clone(), f(v)?))).collect())
}

fn archive_of(v: &J) -> Option<Archive> {
    Some(obj_map(v, |file| Some(obj_map(file, |t| t.as_str().map(str::to_owned)))))
}

impl FakeReader {
    fn lock(&self) -> std::sync::MutexGuard<'_, Data> {
        self.data.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// `game.contentData(data)`: the game's data from now on, each part given replacing that part.
    pub fn set(&self, a: &J) {
        let mut d = self.lock();
        d.layered = None;
        self.revision.fetch_add(1, Ordering::Relaxed);
        if let Some(t) = a.get("tables") {
            d.tables = obj_map(t, |rows| rows.as_array().cloned());
        }
        if let Some(t) = a.get("texts") {
            d.texts = obj_map(t, archive_of);
        }
        if let Some(c) = a.get("components") {
            d.components = obj_map(c, |a| Some(obj_map(a, |v| Some(v.clone()))));
        }
        if let Some(placements) = a.get("placements") {
            d.placements = obj_map(placements, |rows| rows.as_array().cloned());
        }
        if let Some(m) = a.get("maps") {
            d.maps = obj_map(m, |f| f.as_str().map(str::to_owned));
        }
        if let Some(m) = a.get("mapFrames") {
            d.map_frames = obj_map(m, |f| f.is_object().then(|| f.clone()));
        }
        if let Some(m) = a.get("mapParams") {
            d.map_params = obj_map(m, |f| f.is_object().then(|| f.clone()));
        }
        if let Some(m) = a.get("items") {
            d.items = obj_map(m, |f| f.is_object().then(|| f.clone()));
        }
        if let Some(m) = a.get("mapIcons") {
            d.map_icons = m.as_array().into_iter().flatten().filter_map(|n| n.as_str().map(str::to_owned)).collect();
        }
        if let Some(l) = a.get("language").and_then(J::as_str) {
            d.language = Some(l.to_owned());
        }
    }

    /// The game's language (`en-US` unless the test gave one).
    pub fn language(&self) -> String {
        self.lock().language.clone().unwrap_or_else(|| "en-US".into())
    }

    /// The content stage's outputs (`game.content.outputs`): its text archives served over the game's, and its rows,
    /// changed placements and packs (`layered`).
    pub fn staged(&self, outputs: &J) {
        let mut staged: BTreeMap<String, Archive> = BTreeMap::new();
        for (path, v) in outputs.as_object().into_iter().flatten() {
            let Some(rest) = path.strip_prefix("patches/texts-") else { continue };
            let Some(code) = rest.split('-').next() else { continue };
            let Some(file) = v.get("file").and_then(J::as_str) else { continue };
            let labels = staged.entry(code.to_owned()).or_default().entry(file.to_owned()).or_default();
            for t in v.get("texts").and_then(J::as_array).into_iter().flatten() {
                if let (Some(l), Some(x)) = (t.get("label").and_then(J::as_str), t.get("text").and_then(J::as_str)) {
                    labels.insert(l.to_owned(), x.to_owned());
                }
            }
        }
        let mut d = self.lock();
        d.staged = staged;
        d.outputs = outputs.clone();
        d.layered = None;
        self.revision.fetch_add(1, Ordering::Relaxed);
    }

    /// The archive's code of a language (`None`: the game's own), or the game's error.
    fn code(&self, language: Option<&str>) -> Result<String, (ErrorClass, String)> {
        let lang = language.map_or_else(|| self.language(), str::to_owned);
        let d = self.lock();
        content::read::archive_code(&lang)
            .filter(|c| d.texts.contains_key(*c) || d.staged.contains_key(*c))
            .map(str::to_owned)
            .ok_or_else(|| {
                let shown: String = lang.chars().take(40).collect();
                (
                    ErrorClass::Argument,
                    format!("no text archive of the language \"{shown}\" in this game (an archive's code such as USen, or a language such as en-GB)"),
                )
            })
    }

    /// A map's placements as the test gave them (`None`: no such map), each a change changed in its place, those
    /// that pass the filter.
    fn placements(&self, map: &str, param: Option<&str>, actor: Option<&str>) -> Option<Vec<J>> {
        let mut d = self.lock();
        d.layered();
        let d = &*d;
        let changed = d.layered.as_ref().and_then(|l| l.placements.get(map));
        let rows = d.placements.get(map)?;
        Some(
            rows.iter()
                .enumerate()
                .map(|(i, row)| changed.and_then(|c| c.get(&i)).unwrap_or(row))
                .filter(|row| {
                    actor.is_none_or(|name| row.get("actor").and_then(J::as_str) == Some(name))
                        && param.is_none_or(|key| row.get("params").and_then(|params| params.get(key)).is_some())
                })
                .cloned()
                .collect(),
        )
    }

    /// A text as the game's reader gives it: with its tags as written, or plain.
    fn text_in(&self, code: &str, file: &str, label: &str, tags: bool) -> Option<String> {
        let d = self.lock();
        let t = [&d.staged, &d.texts]
            .iter()
            .find_map(|a| a.get(code).and_then(|f| f.get(file)).and_then(|l| l.get(label)))?
            .clone();
        drop(d);
        if tags {
            return Some(t);
        }
        let enc = content::text::Encoding::Utf8;
        match content::text::tags::encode(enc, &t, content::text::Tags::game()) {
            Ok(bytes) => Some(content::read::plain(&bytes, enc)),
            Err(e) => {
                host_sys::log::warn(&format!("mods: content.read: {file}'s {label}: {e}"));
                None
            }
        }
    }

    /// The row of `key` in `table`, as the game's reader finds it: the content stage's rows over the test's.
    fn row(&self, table: &str, key: &str) -> Result<Option<J>, (ErrorClass, String)> {
        let mut d = self.lock();
        if !d.tables.contains_key(table) {
            return Err((ErrorClass::UnknownName, format!("no table \"{table}\" in this game (RSDB/)")));
        }
        d.layered();
        let d = &*d;
        let changed = d.layered.as_ref().and_then(|l| l.tables.get(table));
        let rows = changed.or_else(|| d.tables.get(table)).into_iter().flatten();
        Ok(rows.into_iter().find(|r| r.get("__RowId").and_then(J::as_str) == Some(key)).cloned())
    }

    /// The actor an actor's ActorInfo row names for its name (`ActorName`), when another, as the game's reader reads
    /// it: the field alone, so a row too large to read whole still names it.
    fn named_as(&self, actor: &str) -> Option<String> {
        let row = self.row("ActorInfo", actor).ok().flatten()?;
        row.get("ActorName").and_then(J::as_str).filter(|a| *a != actor).map(str::to_owned)
    }
}

fn json_text(t: Option<String>) -> Option<String> {
    t.map(|t| J::String(t).to_string())
}

impl ContentReader for FakeReader {
    fn language(&self) -> String {
        FakeReader::language(self)
    }

    fn revision(&self) -> u64 {
        self.revision.load(Ordering::Relaxed)
    }

    fn has_row(&self, table: &str, key: &str) -> Option<bool> {
        let mut d = self.lock();
        // (a table the test did not give is not known: as one the game could not read)
        if !d.tables.contains_key(table) {
            return None;
        }
        d.layered();
        let d = &*d;
        let changed = d.layered.as_ref().and_then(|l| l.tables.get(table));
        let rows = changed.or_else(|| d.tables.get(table)).into_iter().flatten();
        Some(rows.into_iter().any(|r| r.get("__RowId").and_then(J::as_str) == Some(key)))
    }

    fn read(&self, job: &ReadJob) -> Result<Option<String>, (ErrorClass, String)> {
        match job {
            ReadJob::Row { table, key } => {
                Ok(self.row(table, key)?.and_then(|r| capped(r.to_string(), &format!("{table}'s row {key}"))))
            }
            ReadJob::Text { language, file, label, tags } => {
                let code = self.code(language.as_deref())?;
                Ok(json_text(self.text_in(&code, file, label, *tags)))
            }
            ReadJob::ActorName { language, actor, tags } => {
                let code = self.code(language.as_deref())?;
                let named =
                    |a: &str| NAME_FILES.iter().find_map(|f| self.text_in(&code, f, &format!("{a}_Name"), *tags));
                Ok(json_text(named(actor).or_else(|| self.named_as(actor).as_deref().and_then(named))))
            }
            ReadJob::Item { language, actor } => {
                // (as the game's: the name under the alias, else the actor; the icon the test says the game has)
                let code = self.code(language.as_deref())?;
                let Some(it) = self.lock().items.get(actor).cloned() else { return Ok(None) };
                let alias = it.get("alias").and_then(J::as_str).filter(|a| *a != actor.as_str());
                let named = |a: &str| self.text_in(&code, NAME_FILES[0], &format!("{a}_Name"), false);
                let name = alias.and_then(named).or_else(|| named(actor));
                let bundle: Vec<String> = it
                    .get("bundle")
                    .and_then(J::as_array)
                    .into_iter()
                    .flatten()
                    .filter_map(|b| b.as_str().map(str::to_owned))
                    .collect();
                let icon = it.get("icon").and_then(J::as_str);
                Ok(Some(content::read::item_json(name.as_deref(), icon, alias, &bundle)))
            }
            ReadJob::MapName { language, map, tags } => {
                let code = self.code(language.as_deref())?;
                let folder = self.lock().maps.get(map).cloned();
                Ok(json_text(
                    self.text_in(&code, LOCATION_FILE, place_stem(map), *tags)
                        .or_else(|| folder.and_then(|b| self.text_in(&code, LOCATION_FILE, &b, *tags))),
                ))
            }
            ReadJob::Component { actor, name } => {
                let mut d = self.lock();
                d.layered();
                let d = &*d;
                let c = d.layered.as_ref().and_then(|l| l.component(&d.components, actor, name));
                Ok(c.and_then(|c| capped(c.to_string(), &format!("{actor}'s {name}"))))
            }
            ReadJob::Placements { map, param, actor, .. } => {
                // (one answer, as the game's whole read: at most its 8 MiB of JSON together)
                let Some(rows) = self.placements(map, param.as_deref(), actor.as_deref()) else { return Ok(None) };
                let json = J::Array(rows).to_string();
                if json.len() > content::read::PLACEMENTS_JSON {
                    return Err((
                        ErrorClass::Limit,
                        format!(
                            "map {map}: its placements are over {} KiB as JSON (read fewer: options.param or options.actor)",
                            content::read::PLACEMENTS_JSON >> 10
                        ),
                    ));
                }
                Ok(Some(json))
            }
            ReadJob::MapFrame { map } => Ok(self.lock().map_frames.get(map).map(|f| {
                // (as the game answers: an area's floors are none, its picture drawn on whole unless said; a floor's
                //  height unknown, no places and no rooms unless said)
                let mut f = f.clone();
                if let Some(o) = f.as_object_mut() {
                    let floors = o.entry("floors").or_insert_with(|| J::Array(Vec::new()));
                    for fl in floors.as_array_mut().into_iter().flatten().filter_map(J::as_object_mut) {
                        fl.entry("y").or_insert(J::Null);
                        fl.entry("places").or_insert_with(|| J::Array(Vec::new()));
                        fl.entry("rooms").or_insert_with(|| J::Array(Vec::new()));
                    }
                    o.entry("drawn")
                        .or_insert_with(|| serde_json::json!({ "left": 0, "top": 0, "right": 1, "bottom": 1 }));
                }
                f.to_string()
            })),
            ReadJob::MapParam { page } => {
                // (as the game answers: the file it was read from, and no map screen's place, capture or dungeon
                //  unless said; a page past the game's cap is its LimitError)
                let Some(json) = self.lock().map_params.get(page).map(|p| {
                    let mut p = p.clone();
                    if let Some(o) = p.as_object_mut() {
                        o.insert("page".into(), J::String(page.clone()));
                        o.insert("file".into(), J::String(map_param_file(page).into()));
                        for k in ["menu", "capture", "dungeon"] {
                            o.entry(k).or_insert(J::Null);
                        }
                    }
                    p.to_string()
                }) else {
                    return Ok(None);
                };
                if json.len() > content::read::JSON {
                    return Err((
                        ErrorClass::Limit,
                        format!("map page {page}: it is over {} KiB as JSON", content::read::JSON >> 10),
                    ));
                }
                Ok(Some(json))
            }
            ReadJob::MapPages => {
                // (as the game lists them: the normal quest's pages, then Master Quest's, each with its file, place
                //  and capture as the test gave them)
                let d = self.lock();
                let (normal, master): (Vec<_>, Vec<_>) =
                    d.map_params.iter().partition(|(page, _)| content::read::master_quest_base(page).is_none());
                let list: Vec<J> = normal
                    .into_iter()
                    .chain(master)
                    .map(|(page, p)| {
                        let of = |k: &str| p.get(k).filter(|v| v.is_object()).cloned().unwrap_or(J::Null);
                        serde_json::json!({
                            "page": page, "file": map_param_file(page), "menu": of("menu"), "capture": of("capture"),
                        })
                    })
                    .collect();
                let json = J::Array(list).to_string();
                if json.len() > content::read::JSON {
                    return Err((
                        ErrorClass::Limit,
                        format!("the maps files' pages are over {} KiB as JSON", content::read::JSON >> 10),
                    ));
                }
                Ok(Some(json))
            }
        }
    }

    fn read_parts(&self, job: &ReadJob, out: &mut dyn PartSink) -> Option<Result<bool, (ErrorClass, String)>> {
        // (a map's placements in parts, as the game's reader sends them, so a whole map of any size is answered; a
        //  whole read is one answer: `read`)
        let ReadJob::Placements { map, param, actor, whole: false } = job else { return None };
        let Some(rows) = self.placements(map, param.as_deref(), actor.as_deref()) else { return Some(Ok(false)) };
        Some(send_parts(map, &rows, out))
    }
}

/// A row's or a component's answer, which the game's reader makes no larger than [`content::read::JSON`] bytes: past
/// it, the game's warning and null, as the game answers it.
fn capped(json: String, what: &str) -> Option<String> {
    if json.len() <= content::read::JSON {
        return Some(json);
    }
    host_sys::log::warn(&format!("mods: content.read: {what}: it is over {} KiB as JSON", content::read::JSON >> 10));
    None
}

/// The maps file a page of the test's `mapParams` is read from, as the game's are: Master Quest's for a Master Quest
/// map's page (`<map>_MQ`), else the normal quest's.
fn map_param_file(page: &str) -> &'static str {
    if content::read::master_quest_base(page).is_some() {
        content::read::MAP_PARAM_MQ_FILE
    } else {
        content::read::MAP_PARAM_FILE
    }
}

/// A map's placements sent through `out` in parts of about [`PART_BYTES`], each a JSON array of whole placements, the
/// last saying it is (an empty map: one empty part). A placement over [`content::read::JSON`] bytes is the game's
/// LimitError, before any part is sent. `Ok(true)`: sent, or stopped as `out` said (its promise let go).
fn send_parts(map: &str, rows: &[J], out: &mut dyn PartSink) -> Result<bool, (ErrorClass, String)> {
    let members: Vec<String> = rows.iter().map(J::to_string).collect();
    // (in a part of its own, its brackets counted)
    if let Some((row, _)) = rows.iter().zip(&members).find(|(_, m)| m.len() + 2 > content::read::JSON) {
        let file = row.get("file").and_then(J::as_str).unwrap_or(map);
        return Err((
            ErrorClass::Limit,
            format!("map {map}: a placement of {file} is over {} KiB as JSON", content::read::JSON >> 10),
        ));
    }
    let mut parts: Vec<String> = Vec::new();
    let mut part = String::new();
    for m in &members {
        // (as the game's: a part with others in it never goes past a value's bytes, its brackets counted)
        if !part.is_empty() && part.len() + 1 + m.len() + 2 > content::read::JSON {
            parts.push(std::mem::take(&mut part));
        }
        if !part.is_empty() {
            part.push(',');
        }
        part.push_str(m);
        if part.len() >= PART_BYTES {
            parts.push(std::mem::take(&mut part));
        }
    }
    if !part.is_empty() || parts.is_empty() {
        parts.push(part);
    }
    let n = parts.len();
    for (i, p) in parts.iter().enumerate() {
        match out.part(&format!("[{p}]"), i + 1 == n) {
            Ok(()) => {}
            Err(PartStop::Gone) => return Ok(true),
            Err(PartStop::Refused(why)) => return Err((ErrorClass::Host, why)),
        }
    }
    Ok(true)
}

/// A made-up picture, one grey, `w` x `h`.
fn grey(w: u32, h: u32) -> (u32, u32, Vec<u8>) {
    (w, h, [0x80, 0x80, 0x80, 0xFF].repeat(w as usize * h as usize))
}

/// The fake game's own pictures, as the test's data has them: no item icons; a map picture for each `mapFrames`
/// frame's `picture` and its floors' `back` and `main` (one grey, 72 pixels high and as wide as its frame's edges make
/// it, so a picture shown `contain` lies as the game's would); a map icon of each `mapIcons` name (one grey, 16 x 16).
impl ItemIcons for FakeReader {
    fn icon(&self, _item: &str) -> Result<(u32, u32, Vec<u8>), String> {
        Err("this game has no reader of its item icons".into())
    }

    fn map_picture(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
        let d = self.lock();
        let named = |f: &J| {
            let floors = f.get("floors").and_then(J::as_array).into_iter().flatten();
            let mut pictures = floors.flat_map(|fl| [fl.get("back"), fl.get("main")]).chain([f.get("picture")]);
            pictures.any(|p| p.and_then(J::as_str) == Some(name))
        };
        let f = d.map_frames.values().find(|f| named(f)).ok_or("the game has no map picture of that name")?;
        let n = |k: &str| f.get(k).and_then(J::as_f64).unwrap_or(0.0);
        let (across, down) = ((n("right") - n("left")).abs(), (n("bottom") - n("top")).abs());
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
        let w = if down > 0.0 { (72.0 * across / down).round().clamp(1.0, 2048.0) as u32 } else { 72 };
        Ok(grey(w, 72))
    }

    fn map_icon(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
        if self.lock().map_icons.iter().any(|n| n == name) {
            Ok(grey(16, 16))
        } else {
            Err("the game has no map icon of that name".into())
        }
    }

    fn ui_texture(&self, _name: &str) -> Result<(u32, u32, Vec<u8>), String> {
        // (every name the caller passes is one of the game's: a grey square, as a map icon's)
        Ok(grey(16, 16))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A sink that keeps each part, and says the promise is gone after `gone_after` parts.
    struct Sink {
        parts: Vec<(String, bool)>,
        gone_after: usize,
    }

    impl PartSink for Sink {
        fn part(&mut self, json: &str, last: bool) -> Result<(), PartStop> {
            if self.parts.len() >= self.gone_after {
                return Err(PartStop::Gone);
            }
            self.parts.push((json.to_owned(), last));
            Ok(())
        }
    }

    fn sink() -> Sink {
        Sink { parts: Vec::new(), gone_after: usize::MAX }
    }

    fn job(map: &str, whole: bool) -> ReadJob {
        ReadJob::Placements { map: map.into(), param: None, actor: None, whole }
    }

    /// The fake game's map, however large, is sent in parts of whole placements as the game's reader sends them
    /// (#4048: it was one answer, refused past a value's 256 KiB): each part a value, the last said, every placement
    /// once in order; an empty map one empty part, a map not given null, a whole read one answer.
    #[test]
    fn a_maps_placements_are_sent_in_parts_of_whole_placements() {
        let r = FakeReader::default();
        let rows: Vec<J> = (0..6000)
            .map(|i| serde_json::json!({ "id": format!("{:016x}", i + 1), "actor": "Obj_Pot", "params": { "k": i } }))
            .collect();
        r.set(&serde_json::json!({ "placements": { "Big": rows, "Empty": [] } }));
        let mut out = sink();
        assert_eq!(r.read_parts(&job("Big", false), &mut out), Some(Ok(true)));
        assert!(out.parts.len() > 4, "{} parts", out.parts.len());
        let lasts: Vec<bool> = out.parts.iter().map(|(_, l)| *l).collect();
        assert!(lasts[..lasts.len() - 1].iter().all(|l| !l) && lasts[lasts.len() - 1], "only the last says it is");
        let mut ids = Vec::new();
        for (p, _) in &out.parts {
            assert!(p.len() <= content::read::JSON, "each part is a value: {} bytes", p.len());
            let v: J = serde_json::from_str(p).expect("a part is JSON");
            ids.extend(v.as_array().unwrap().iter().map(|m| m["params"]["k"].as_i64().unwrap()));
        }
        assert_eq!(ids, (0..6000).collect::<Vec<i64>>(), "every placement once, in order");
        let mut out = sink();
        assert_eq!(r.read_parts(&job("Empty", false), &mut out), Some(Ok(true)));
        assert_eq!(out.parts, vec![("[]".to_owned(), true)]);
        assert_eq!(r.read_parts(&job("Nowhere", false), &mut sink()), Some(Ok(false)));
        assert!(r.read_parts(&job("Big", true), &mut sink()).is_none(), "a whole read is one answer");
        // (the promise let go: the read stops, quietly)
        let mut out = Sink { parts: Vec::new(), gone_after: 1 };
        assert_eq!(r.read_parts(&job("Big", false), &mut out), Some(Ok(true)));
        assert_eq!(out.parts.len(), 1);
        // (#4048: a big placement after a part's first starts the next part, never one past a value's bytes)
        let row = |i: u64, bytes: usize| serde_json::json!({ "id": format!("{i:016x}"), "actor": "Obj_N", "name": "n".repeat(bytes) });
        r.set(&serde_json::json!({ "placements": { "Edge": [row(1, 60 << 10), row(2, 210 << 10)] } }));
        let mut out = sink();
        assert_eq!(r.read_parts(&job("Edge", false), &mut out), Some(Ok(true)));
        assert_eq!(out.parts.len(), 2);
        assert!(out.parts.iter().all(|(p, _)| p.len() <= content::read::JSON));
        // (and one placement alone whose part, its brackets counted, would pass a value's bytes is LimitError)
        let pad = row(3, 0).to_string().len();
        r.set(&serde_json::json!({ "placements": { "Fits": [row(3, content::read::JSON - 2 - pad)], "Over": [row(3, content::read::JSON - 1 - pad)] } }));
        let mut out = sink();
        assert_eq!(r.read_parts(&job("Fits", false), &mut out), Some(Ok(true)));
        assert_eq!(out.parts[0].0.len(), content::read::JSON);
        let mut out = sink();
        assert!(matches!(r.read_parts(&job("Over", false), &mut out), Some(Err((ErrorClass::Limit, _)))));
        assert!(out.parts.is_empty());
    }

    /// The game's limits stay: one placement past 256 KiB as JSON is LimitError before any part is sent; the content
    /// module's one answer past 8 MiB is LimitError; a row or a component past 256 KiB is null (the game warns).
    #[test]
    fn the_fake_reader_keeps_the_games_limits() {
        let r = FakeReader::default();
        let blob = "x".repeat(300 << 10);
        let fat = serde_json::json!({ "id": "00000000000000f1", "actor": "Obj_Rock", "params": { "b": blob } });
        let many: Vec<J> = (0..40).map(|_| fat.clone()).collect();
        r.set(&serde_json::json!({
            "placements": { "Fat": [fat], "Many": many },
            "tables": { "ActorInfo": [{ "__RowId": "Big", "b": blob }, { "__RowId": "Small" }] },
        }));
        let mut out = sink();
        let err = r.read_parts(&job("Fat", false), &mut out).unwrap().unwrap_err();
        assert_eq!(err.0, ErrorClass::Limit, "{err:?}");
        assert!(err.1.contains("a placement of") && out.parts.is_empty(), "{err:?}");
        let err = r.read(&job("Many", false)).unwrap_err();
        assert_eq!(err.0, ErrorClass::Limit, "past 8 MiB in one answer: {err:?}");
        assert!(r.read(&job("Fat", false)).unwrap().is_some(), "one answer under 8 MiB");
        let row = |key: &str| r.read(&ReadJob::Row { table: "ActorInfo".into(), key: key.into() }).unwrap();
        assert_eq!(row("Big"), None, "a row past 256 KiB: null, as the game's");
        assert!(row("Small").is_some());
    }

    #[test]
    fn a_maps_place_label_is_its_name_without_its_tails() {
        assert_eq!(place_stem("SunkenPeak_Adult"), "SunkenPeak");
        assert_eq!(place_stem("CopperFord_Child"), "CopperFord");
        assert_eq!(place_stem("Deku_MQ_Child"), "Deku_MQ", "_MQ before the age only");
        assert_eq!(place_stem("Deku_Child_MQ"), "Deku");
        assert_eq!(place_stem("GiantStage"), "GiantStage");
        assert_eq!(place_stem("_Child"), "_Child", "never the whole name");
    }
}
