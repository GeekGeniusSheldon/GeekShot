//! What `content.read`'s two readers share: which files a read reads and how its answer is made of them, over the
//! files as one reader serves them ([`Served`]). The game's reader (`longshot-game::reader`) serves the RomFS as the
//! layers serve it once every mod's change is in; the content stage's ordered view (`crate::loader::view`) serves the
//! game's files with the changes of the mods above the module that reads. So a map's placements and a page of the maps
//! file read the same files, by the same rules, and answer in the same values, whichever reads them.

use std::rc::Rc;

use crate::error::ErrorClass;

/// Why a read failed: its error class and message.
pub type Failure = (ErrorClass, String);

/// A served file's bytes.
pub type Bytes = Rc<Vec<u8>>;

/// The RomFS as a reader serves it.
pub trait Served {
    /// A file, decompressed when its path ends in `.zs`; `None` when there is none or it cannot be read. Shared, so a
    /// reader that keeps a file need not copy it.
    fn file(&self, rel: &str) -> Option<Rc<Vec<u8>>>;
    /// Whether a file is served at `rel`.
    fn exists(&self, rel: &str) -> bool;
    /// A folder as served: each entry's name and whether it is a folder, the game's own first and then those only a
    /// mod's layer has (of two spellings, the first). `None` when neither the game nor a layer has it.
    fn folder(&self, dir: &str) -> Option<Vec<(String, bool)>>;
}

/// `Banc/`'s folders as served: the game's own and those only a mod's layer has.
pub fn banc_folders(s: &dyn Served) -> Result<Vec<String>, String> {
    let list = s.folder("Banc").ok_or("the game's Banc/ folder cannot be listed")?;
    Ok(list.into_iter().filter(|(_, is_dir)| *is_dir).map(|(n, _)| n).collect())
}

/// The tables as served (`RSDB/<name>.rstbl.byml.zs`): the game's own and those a mod's layer adds, a new table or a
/// newer version of one, as the merge serves them. What [`table_file`] chooses from, for both readers.
pub fn table_files(s: &dyn Served) -> Vec<String> {
    s.folder("RSDB")
        .unwrap_or_default()
        .into_iter()
        .filter(|(n, is_dir)| !is_dir && n.ends_with(".rstbl.byml.zs"))
        .map(|(n, _)| format!("RSDB/{n}"))
        .collect()
}

/// The file of `name` among `list` (`"<dir>/<name>.Product.<n>..."`, `<dir>` of any depth), the last by its name where
/// there are several (the highest version).
#[must_use]
pub fn file_of<'a>(list: &'a [String], name: &str) -> Option<&'a str> {
    list.iter()
        .filter(|f| {
            let base = f.rsplit_once('/').map_or(f.as_str(), |(_, b)| b);
            base.strip_prefix(name).is_some_and(|rest| rest.starts_with(".Product."))
        })
        .max()
        .map(String::as_str)
}

/// The file of a table among the game's tables (`RSDB/<table>.Product.<n>.rstbl.byml.zs`, the highest `<n>`), or
/// UnknownNameError.
pub fn table_file(tables: &[String], table: &str) -> Result<String, Failure> {
    file_of(tables, table)
        .map(str::to_owned)
        .ok_or_else(|| (ErrorClass::UnknownName, format!("no table \"{table}\" in this game (RSDB/)")))
}

/// A map's placement files: its `Dynamic` and `Static`, each in the first `Banc/` folder that has it, with the layer
/// each answers as (`dynamic`, `static`). Empty when the map has neither.
pub fn map_files(s: &dyn Served, map: &str) -> Result<Vec<(&'static str, String)>, Failure> {
    let folders = banc_folders(s).map_err(|why| (ErrorClass::Host, format!("map {map}: {why}")))?;
    Ok([("Dynamic", "dynamic"), ("Static", "static")]
        .into_iter()
        .filter_map(|(layer, name)| {
            folders.iter().find_map(|b| {
                let rel = format!("Banc/{b}/{map}_{layer}.bcett.byml.zs");
                s.exists(&rel).then_some((name, rel))
            })
        })
        .collect())
}

/// A map's placements, whole: its `Dynamic` and `Static` files read, the placements that pass the filter as one
/// JSON array. Null when the map has no placement file.
pub fn placements(
    s: &dyn Served,
    map: &str,
    param: Option<&str>,
    actor: Option<&str>,
    whole: bool,
) -> Result<Option<String>, Failure> {
    let host = |m: String| (ErrorClass::Host, m);
    let files = map_files(s, map)?;
    if files.is_empty() {
        return Ok(None);
    }
    let t0 = host_sys::time::now_ns();
    let mut json = String::from("[");
    let mut count = 0usize;
    for (layer, rel) in &files {
        let data = s.file(rel).ok_or_else(|| host(format!("{rel}: it cannot be read or decompressed")))?;
        let q = content::read::PlacementQuery { layer, file: Some(rel), param, actor, whole };
        content::read::placements_json(&data, &q, &mut json, &mut count).map_err(|e| match e {
            content::read::ReadError::PlacementsTooLarge => (
                ErrorClass::Limit,
                format!(
                    "map {map}: its placements are over {} KiB as JSON (read fewer: options.param or options.actor)",
                    content::read::PLACEMENTS_JSON >> 10
                ),
            ),
            e => host(format!("{rel}: {e}")),
        })?;
    }
    json.push(']');
    host_sys::log::info(&format!(
        "mods: content.read: map {map}: {count} placements ({:.1} ms)",
        (host_sys::time::now_ns() - t0) as f64 / 1e6
    ));
    Ok(Some(json))
}

/// The maps file that has the page `page` and its bytes: the normal quest's, else Master Quest's
/// (`content::read::MAP_PARAM_FILES`, each as served). `None` when neither is served or has it; a file that cannot
/// be read or is broken is HostError, a lookup past `content::read::MAP_STEPS` LimitError.
pub fn map_param_file(s: &dyn Served, page: &str) -> Result<Option<(&'static str, Bytes)>, Failure> {
    for rel in content::read::MAP_PARAM_FILES {
        if !s.exists(rel) {
            continue;
        }
        let data =
            s.file(rel).ok_or_else(|| (ErrorClass::Host, format!("{rel}: it cannot be read or decompressed")))?;
        let found = content::read::has_map_page(&data, page).map_err(|e| match e {
            e @ content::read::ReadError::MapPageTooLong => (ErrorClass::Limit, format!("map page {page}: {e}")),
            e => (ErrorClass::Host, format!("{rel}: {e}")),
        })?;
        if found {
            return Ok(Some((rel, data)));
        }
    }
    Ok(None)
}

/// The map screen's two files (`content::read::MAP_MENU_FILE`, `MAP_CAPTURE_FILE`), HostError when one cannot be read.
fn map_screen_files(s: &dyn Served) -> Result<(Bytes, Bytes), Failure> {
    let read = |rel: &str| s.file(rel).ok_or_else(|| (ErrorClass::Host, format!("{rel}: it cannot be read")));
    Ok((read(content::read::MAP_MENU_FILE)?, read(content::read::MAP_CAPTURE_FILE)?))
}

/// Every page of the maps files (`content::read::MAP_PARAM_FILES`, as served), as `content.read.mapPages` lists them:
/// the normal quest's file's pages in its order, then those only Master Quest's has, each with the file `mapParam`
/// reads it from, its map screen's place and its capture (as `mapParam` gives them). Empty when neither file is
/// served. A file that cannot be read or is broken is HostError; a list past `content::read::JSON` bytes LimitError.
/// The log says how many pages each file gave, and which have no capture (a page `pageAt` and a mod cannot place).
pub fn map_pages(s: &dyn Served) -> Result<Option<String>, Failure> {
    let host = |m: String| (ErrorClass::Host, m);
    let t0 = host_sys::time::now_ns();
    let mut pages: Vec<(String, &'static str)> = Vec::new();
    let mut seen = std::collections::BTreeSet::new();
    let mut counts = Vec::new();
    for rel in content::read::MAP_PARAM_FILES {
        if !s.exists(rel) {
            counts.push(format!("{rel}: not served"));
            continue;
        }
        let data = s.file(rel).ok_or_else(|| host(format!("{rel}: it cannot be read or decompressed")))?;
        let names = content::read::map_page_names(&data).map_err(|e| host(format!("{rel}: {e}")))?;
        let (given, before) = (names.len(), pages.len());
        for name in names {
            if seen.insert(name.clone()) {
                pages.push((name, rel));
            }
        }
        counts.push(format!("{rel}: {given} pages, {} of its own", pages.len() - before));
    }
    if pages.is_empty() {
        return Ok(Some("[]".to_owned()));
    }
    let (menu, capture) = map_screen_files(s)?;
    let mut places = Vec::with_capacity(pages.len());
    for (page, _) in &pages {
        let place = content::read::map_menu(&menu, page).map_err(|e| host(format!("map {page}'s place: {e}")))?;
        let frame =
            content::read::map_frame(&menu, &capture, page).map_err(|e| host(format!("map {page}'s frame: {e}")))?;
        places.push((place, frame));
    }
    let entries: Vec<content::read::MapPageEntry<'_>> = pages
        .iter()
        .zip(&places)
        .map(|((page, file), (place, frame))| content::read::MapPageEntry {
            page: page.as_str(),
            file,
            menu: place.as_ref(),
            frame: frame.as_ref(),
        })
        .collect();
    let json = content::read::map_pages_json(&entries).map_err(|_| {
        (ErrorClass::Limit, format!("the maps files' pages are over {} KiB as JSON", content::read::JSON >> 10))
    })?;
    let uncaptured: Vec<&str> = entries.iter().filter(|e| e.frame.is_none()).map(|e| e.page).take(40).collect();
    host_sys::log::info(&format!(
        "mods: content.read: map pages: {} ({}); {} without a capture{}{} ({:.1} ms)",
        entries.len(),
        counts.join("; "),
        entries.iter().filter(|e| e.frame.is_none()).count(),
        if uncaptured.is_empty() { "" } else { ": " },
        uncaptured.join(", "),
        (host_sys::time::now_ns() - t0) as f64 / 1e6
    ));
    Ok(Some(json))
}

/// A page of the maps files, from the one that has it ([`map_param_file`]: the normal quest's, else Master Quest's),
/// with its map screen's place and capture (the map screen's two files, as `map_menu` and `map_frame` read them: a
/// place with no capture keeps its place; a Master Quest page its normal quest's) and its dungeon (its map's game
/// parameters, through their `$parent`s, naming a DungeonParam). Null when no maps file is served or has such a page.
pub fn map_param(s: &dyn Served, page: &str) -> Result<Option<String>, Failure> {
    let host = |m: String| (ErrorClass::Host, m);
    let t0 = host_sys::time::now_ns();
    // (no such page: nothing else read)
    let Some((rel, data)) = map_param_file(s, page)? else { return Ok(None) };
    let map = page;
    let read = |rel: &str| s.file(rel).ok_or_else(|| host(format!("{rel}: it cannot be read")));
    let (menu, capture) = map_screen_files(s)?;
    let place = content::read::map_menu(&menu, map).map_err(|e| host(format!("map {map}'s place: {e}")))?;
    let frame = content::read::map_frame(&menu, &capture, map).map_err(|e| host(format!("map {map}'s frame: {e}")))?;
    // (the map's game parameters, then those it inherits, until one names a DungeonParam)
    let mut dungeon = None;
    let mut at = Some(map.to_owned());
    for _ in 0..4 {
        let Some(name) = at.take() else { break };
        let rel = content::read::game_banc_param_file(&name);
        if !s.exists(&rel) {
            break;
        }
        let (param, parent) = content::read::game_banc_links(&read(&rel)?).map_err(|e| host(format!("{rel}: {e}")))?;
        if let Some(param) = param {
            let rel = content::read::dungeon_param_file(&param);
            if s.exists(&rel) {
                let d = content::read::map_dungeon(&read(&rel)?, &param).map_err(|e| host(format!("{rel}: {e}")))?;
                dungeon = Some(d);
            }
            break;
        }
        at = parent;
    }
    let at = content::read::MapPage { menu: place.as_ref(), frame: frame.as_ref(), dungeon: dungeon.as_ref() };
    let json = content::read::map_param_in(&data, rel, page, &at).map_err(|e| match e {
        content::read::ReadError::DocTooLarge { .. } => {
            (ErrorClass::Limit, format!("map page {page}: it is over {} KiB as JSON", content::read::JSON >> 10))
        }
        e @ content::read::ReadError::MapPageTooLong => (ErrorClass::Limit, format!("map page {page}: {e}")),
        e => host(format!("{rel}: {e}")),
    })?;
    host_sys::log::info(&format!(
        "mods: content.read: map page {page} of {rel}: {} ({:.1} ms)",
        json.as_ref().map_or_else(|| "none".to_owned(), |j| format!("{} bytes as JSON", j.len())),
        (host_sys::time::now_ns() - t0) as f64 / 1e6
    ));
    Ok(json)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_highest_version_of_a_name_is_its_file() {
        let list = vec![
            "RSDB/ActorInfo.Product.100.rstbl.byml.zs".to_owned(),
            "RSDB/ActorInfo.Product.110.rstbl.byml.zs".to_owned(),
            "RSDB/ActorInfoX.Product.120.rstbl.byml.zs".to_owned(),
        ];
        assert_eq!(file_of(&list, "ActorInfo"), Some("RSDB/ActorInfo.Product.110.rstbl.byml.zs"));
        assert_eq!(file_of(&list, "Actor"), None);
        // (a folder deeper than one: the name is the path's last part)
        let deep = vec!["UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.bntx.zs".to_owned()];
        assert_eq!(file_of(&deep, "Common"), Some(deep[0].as_str()));
        assert_eq!(table_file(&list, "Nope").unwrap_err().0, ErrorClass::UnknownName);
    }

    /// Files served from memory: made-up maps files and map screen files, shaped as the game's.
    struct Files(std::collections::BTreeMap<String, Rc<Vec<u8>>>);

    impl Served for Files {
        fn file(&self, rel: &str) -> Option<Rc<Vec<u8>>> {
            self.0.get(rel).cloned()
        }
        fn exists(&self, rel: &str) -> bool {
            self.0.contains_key(rel)
        }
        fn folder(&self, _dir: &str) -> Option<Vec<(String, bool)>> {
            None
        }
    }

    fn doc(root: content::byml::Node) -> Rc<Vec<u8>> {
        Rc::new(content::byml::Document { big_endian: false, version: 7, root: Some(root) }.write().unwrap())
    }

    /// A maps file of the pages `pages`, each with a `MinFloor` of `floor`.
    fn maps(pages: &[(&str, i32)]) -> Rc<Vec<u8>> {
        use content::byml::{Dict, Node};
        let mut root = Dict::new();
        for (page, floor) in pages {
            let mut p = Dict::new();
            p.insert("MinFloor", Node::Int(*floor));
            root.insert(*page, Node::Dict(p));
        }
        doc(Node::Dict(root))
    }

    /// The game's files as these tests serve them: the normal quest's maps file (`Cave`, `Field`), Master Quest's
    /// (`Cave` again, `Cave_MQ`) when `mq`, and a map screen whose one place, `Cave`, has a capture 50 m high.
    fn files(mq: bool) -> Files {
        use content::byml::{Dict, Node};
        let strs = |v: &[&str]| Node::Array(v.iter().map(|s| Node::string(s)).collect());
        let mut place = Dict::new();
        place.insert("LocationName", Node::string("Cave"));
        place.insert("BancName", strs(&["Cave"]));
        place.insert("TextureName", strs(&["Cave"]));
        let mut menu = Dict::new();
        menu.insert("MapMenuParamArray", Node::Array(vec![Node::Dict(place)]));
        let mut camera = Dict::new();
        camera.insert("X", Node::Float(1.0));
        camera.insert("Z", Node::Float(2.0));
        let mut capture = Dict::new();
        capture.insert("CameraPos", Node::Dict(camera));
        capture.insert("Height", Node::Float(50.0));
        capture.insert("IsDungeon", Node::Bool(true));
        let mut captures = Dict::new();
        captures.insert("MapCaptureParamArray", Node::Array(vec![Node::Dict(capture)]));
        let mut f = std::collections::BTreeMap::new();
        f.insert(content::read::MAP_PARAM_FILE.to_owned(), maps(&[("Cave", -1), ("Field", 0)]));
        if mq {
            f.insert(content::read::MAP_PARAM_MQ_FILE.to_owned(), maps(&[("Cave", -1), ("Cave_MQ", -2)]));
        }
        f.insert(content::read::MAP_MENU_FILE.to_owned(), doc(Node::Dict(menu)));
        f.insert(content::read::MAP_CAPTURE_FILE.to_owned(), doc(Node::Dict(captures)));
        Files(f)
    }

    fn value(json: Option<String>) -> serde_json::Value {
        serde_json::from_str(&json.expect("an answer")).expect("JSON")
    }

    /// A Master Quest page (#4048) is read from Master Quest's maps file, which `file` names, with its normal quest's
    /// map's place and capture; a page of both files is the normal quest's; without Master Quest's file it is none.
    #[test]
    fn a_master_quest_page_is_read_from_master_quests_maps_file() {
        let s = files(true);
        let mq = value(map_param(&s, "Cave_MQ").unwrap());
        assert_eq!(mq["file"], content::read::MAP_PARAM_MQ_FILE);
        assert_eq!((mq["page"].as_str(), mq["MinFloor"].as_i64()), (Some("Cave_MQ"), Some(-2)));
        assert_eq!(mq["menu"]["location"], "Cave", "its normal quest's place");
        assert_eq!(mq["capture"]["height"].as_f64(), Some(50.0), "and capture: its scale");
        let cave = value(map_param(&s, "Cave").unwrap());
        assert_eq!(cave["file"], content::read::MAP_PARAM_FILE, "a page of both files: the normal quest's");
        assert_eq!(map_param(&s, "Nowhere").unwrap(), None);
        assert_eq!(map_param(&files(false), "Cave_MQ").unwrap(), None, "no Master Quest file: no such page");
        let (rel, _) = map_param_file(&s, "Cave_MQ").unwrap().unwrap();
        assert_eq!(rel, content::read::MAP_PARAM_MQ_FILE);
    }

    /// `mapPages` lists the normal quest's pages, then those only Master Quest's file has (a page of both once), each
    /// with the file `mapParam` reads it from, its place and its capture; none when no maps file is served.
    #[test]
    fn the_map_pages_are_both_files_pages_each_once() {
        let pages = value(map_pages(&files(true)).unwrap());
        let listed: Vec<(String, String, Option<f64>)> = pages
            .as_array()
            .unwrap()
            .iter()
            .map(|p| {
                let file = p["file"].as_str().unwrap();
                let which = if file == content::read::MAP_PARAM_MQ_FILE { "mq" } else { "normal" };
                (p["page"].as_str().unwrap().to_owned(), which.to_owned(), p["capture"]["height"].as_f64())
            })
            .collect();
        let row = |p: &str, f: &str, h: Option<f64>| (p.to_owned(), f.to_owned(), h);
        assert_eq!(
            listed,
            vec![row("Cave", "normal", Some(50.0)), row("Field", "normal", None), row("Cave_MQ", "mq", Some(50.0))]
        );
        assert_eq!(pages[1]["menu"], serde_json::Value::Null);
        assert_eq!(value(map_pages(&files(false)).unwrap()).as_array().unwrap().len(), 2);
        assert_eq!(map_pages(&Files(std::collections::BTreeMap::new())).unwrap().as_deref(), Some("[]"));
    }
}
