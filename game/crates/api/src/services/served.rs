//! What `content.read`'s two readers share: which files a read reads and how its answer is made of them, over the
//! files as one reader serves them ([`Served`]). The game's reader (`longshot-game::reader`) serves the RomFS as the
//! layers serve it once every mod's change is in; the content stage's ordered view (`crate::loader::view`) serves the
//! game's files with the changes of the mods above the module that reads. So a map's placements and a page of the maps
//! file read the same files, by the same rules, and answer in the same values, whichever reads them.

use std::rc::Rc;

use crate::error::ErrorClass;

/// Why a read failed: its error class and message.
pub type Failure = (ErrorClass, String);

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

/// A page of the maps file, with its map screen's place and capture (the map screen's two files, as `map_menu` and
/// `map_frame` read them: a place with no capture keeps its place) and its dungeon (its map's game parameters, through
/// their `$parent`s, naming a DungeonParam). Null when no maps file is served or it has no such page.
pub fn map_param(s: &dyn Served, page: &str) -> Result<Option<String>, Failure> {
    let host = |m: String| (ErrorClass::Host, m);
    let rel = content::read::MAP_PARAM_FILE;
    if !s.exists(rel) {
        return Ok(None);
    }
    let t0 = host_sys::time::now_ns();
    let data = s.file(rel).ok_or_else(|| host(format!("{rel}: it cannot be read or decompressed")))?;
    // (no such page: nothing else read)
    let found = content::read::has_map_page(&data, page).map_err(|e| match e {
        e @ content::read::ReadError::MapPageTooLong => (ErrorClass::Limit, format!("map page {page}: {e}")),
        e => host(format!("{rel}: {e}")),
    })?;
    if !found {
        return Ok(None);
    }
    let map = page;
    let read = |rel: &str| s.file(rel).ok_or_else(|| host(format!("{rel}: it cannot be read")));
    let (menu, capture) = (read(content::read::MAP_MENU_FILE)?, read(content::read::MAP_CAPTURE_FILE)?);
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
    let json = content::read::map_param(&data, page, &at).map_err(|e| match e {
        content::read::ReadError::DocTooLarge { .. } => {
            (ErrorClass::Limit, format!("map page {page}: it is over {} KiB as JSON", content::read::JSON >> 10))
        }
        e @ content::read::ReadError::MapPageTooLong => (ErrorClass::Limit, format!("map page {page}: {e}")),
        e => host(format!("{rel}: {e}")),
    })?;
    host_sys::log::info(&format!(
        "mods: content.read: map page {page} of {rel}: {} ({:.1} ms)",
        if json.is_some() { "read" } else { "none" },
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
}
