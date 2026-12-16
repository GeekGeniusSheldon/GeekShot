//! GameBanana, the mod site the game's community shares most mods on, read for the builder's `mod gamebanana` ops
//! ([`crate::service`]): the game's mods listed, searched and sorted, one mod's page (its texts, pictures and files),
//! and a file's download. What the ops do with a downloaded file (unpacked, its mods found, installed with where they
//! came from) is the service's.
//!
//! GameBanana is opt-in, per PC as the sources are ([`Switch`]: `<cache>/mods/gamebanana.json`, off until the player
//! turns it on). It is no signed source: a mod from it is installed as a mod of the player's own (into the profile's
//! `mods/`, [`crate::profile::Pin::Manual`]) with its origin written beside it in the profile ([`Origin`]), and a pack
//! that pins one pins its content hash, checked before anything is kept.
//!
//! Only GameBanana's own addresses are asked for: its API (`https://gamebanana.com/apiv11/...` and the item data at
//! `https://api.gamebanana.com/Core/Item/Data`), and a file's download at `https://gamebanana.com/dl/<file>`, which
//! curl follows to wherever GameBanana serves it (HTTPS alone, on every redirect). A preview picture's address is
//! given only when it is on `images.gamebanana.com` (the launcher fetches the pictures itself). Every text GameBanana
//! sends is plain text here: its HTML made into paragraphs, control and invisible formatting characters taken out.

use std::collections::BTreeMap;

use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::net::{Net, Watch};
use crate::ops::OpError;

/// GameBanana's host.
pub const HOST: &str = "gamebanana.com";
/// The game's id on GameBanana.
pub const GAME_ID: u64 = 26242;
/// Mods a page of a search or of the browse list.
pub const PAGE_SIZE: usize = 15;
/// The most bytes an answer of GameBanana's API may have.
const JSON_MAX: u64 = 4 << 20;
/// The item data API, which gives many mods' files in one request.
const ITEM_API: &str = "https://api.gamebanana.com/Core/Item/Data";
/// The host of GameBanana's pictures.
const IMAGE_HOST: &str = "images.gamebanana.com";
/// The most characters of a text kept (a description, a licence).
const TEXT_MAX: usize = 64 << 10;

/// A mod's page on GameBanana.
#[must_use]
pub fn page_url(id: u64) -> String {
    format!("https://{HOST}/mods/{id}")
}

/// A file's download.
#[must_use]
pub fn download_url(file: u64) -> String {
    format!("https://{HOST}/dl/{file}")
}

/// The orders GameBanana lists the game's mods in.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Sort {
    /// The game's feed as GameBanana orders it; for a search, the best matches first.
    #[default]
    Default,
    /// The most downloaded first (the browse list's; a search's is [`Sort::Popular`]).
    MostDownloaded,
    /// The most liked first (the browse list's; a search's is [`Sort::Popular`]).
    MostLiked,
    /// A search's one order by popularity (the browse list's is [`Sort::MostDownloaded`]).
    Popular,
    /// The newest first.
    Newest,
    /// The last updated first.
    Updated,
}

impl Sort {
    /// The orders offered when `searching` or not, in the order a picker shows them.
    #[must_use]
    pub fn options(searching: bool) -> &'static [Sort] {
        if searching {
            &[Sort::Default, Sort::Popular, Sort::Newest, Sort::Updated]
        } else {
            &[Sort::Default, Sort::MostDownloaded, Sort::MostLiked, Sort::Newest, Sort::Updated]
        }
    }

    /// This order as one of [`Sort::options`] when `searching` or not: downloads and likes are popularity in a search,
    /// popularity is downloads in the browse list.
    #[must_use]
    pub fn fitted(self, searching: bool) -> Sort {
        match (self, searching) {
            (Sort::MostDownloaded | Sort::MostLiked, true) => Sort::Popular,
            (Sort::Popular, false) => Sort::MostDownloaded,
            (s, _) => s,
        }
    }

    /// Its name, as the ops and the command line take it.
    #[must_use]
    pub fn name(self) -> &'static str {
        match self {
            Sort::Default => "default",
            Sort::MostDownloaded => "most_downloaded",
            Sort::MostLiked => "most_liked",
            Sort::Popular => "popular",
            Sort::Newest => "newest",
            Sort::Updated => "updated",
        }
    }

    /// The order named `name`.
    #[must_use]
    pub fn parse(name: &str) -> Option<Sort> {
        [Sort::Default, Sort::MostDownloaded, Sort::MostLiked, Sort::Popular, Sort::Newest, Sort::Updated]
            .into_iter()
            .find(|s| s.name() == name)
    }

    /// The `Mod/Index` order the browse list asks for (none: the game's own feed).
    fn browse_sort(self) -> Option<&'static str> {
        match self.fitted(false) {
            Sort::Default => None,
            Sort::MostDownloaded | Sort::Popular => Some("Generic_MostDownloaded"),
            Sort::MostLiked => Some("Generic_MostLiked"),
            Sort::Newest => Some("Generic_Newest"),
            Sort::Updated => Some("Generic_LatestUpdated"),
        }
    }

    /// A search's order.
    fn search_order(self) -> &'static str {
        match self.fitted(true) {
            Sort::Default => "best_match",
            Sort::MostDownloaded | Sort::MostLiked | Sort::Popular => "popularity",
            Sort::Newest => "date",
            Sort::Updated => "udate",
        }
    }
}

/// Whether GameBanana is on for this PC: `<cache>/mods/gamebanana.json`, `{"v": 1, "on": true}` (none: off).
pub struct Switch {
    file: std::path::PathBuf,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SwitchFile {
    v: u32,
    on: bool,
}

impl Switch {
    /// The switch of the builder's cache `cache`.
    #[must_use]
    pub fn of(cache: &std::path::Path) -> Self {
        Self { file: cache.join("mods").join("gamebanana.json") }
    }

    /// Whether it is on (a file that is not one: off).
    #[must_use]
    pub fn on(&self) -> bool {
        std::fs::read(&self.file)
            .ok()
            .and_then(|b| serde_json::from_slice::<SwitchFile>(&b).ok())
            .is_some_and(|f| f.v == 1 && f.on)
    }

    /// Turned on or off.
    pub fn set(&self, on: bool) -> Result<(), OpError> {
        let text = serde_json::to_vec(&SwitchFile { v: 1, on }).unwrap_or_default();
        if let Some(dir) = self.file.parent() {
            std::fs::create_dir_all(dir).map_err(|e| OpError::new("failed", format!("{}: {e}", dir.display())))?;
        }
        build_base::fsx::write_atomic(&self.file, &text)
            .map_err(|e| OpError::new("failed", format!("{}: {e}", self.file.display())))
    }

    /// Refused (`refused`) when it is off.
    pub fn require(&self) -> Result<(), OpError> {
        if self.on() {
            Ok(())
        } else {
            // (its own code, not `refused`: it passes once the player turns GameBanana on, which a client may offer)
            Err(OpError::new("gamebanana_off", "GameBanana is off on this PC (mod gamebanana on turns it on)"))
        }
    }
}

/// Where a mod installed from GameBanana came from: the `"gamebanana"` key of its entry in the profile's `"mods"`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Origin {
    /// The mod's id on GameBanana.
    #[serde(rename = "mod")]
    pub mod_id: u64,
    /// The file installed: GameBanana's id of it.
    pub file: u64,
    /// The file's name (may be empty: a pack's pin names none).
    #[serde(default)]
    pub file_name: String,
    /// The file's version, as GameBanana lists it (may be empty).
    #[serde(default)]
    pub version: String,
    /// The mod's name on GameBanana when it was installed (may be empty: a pack's pin names none).
    #[serde(default)]
    pub name: String,
    /// The name the mod was given when it is in the emulators' layout at the file's root (its id and its `mod.toml`
    /// made from it): a pack pins it, so its content hash comes out the same.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub named: Option<String>,
    /// The mod's content hash as it was checked to come from the file (an install's, an adopt's, a pack's pin): an
    /// export pins the file only while the mod's files still have it (empty: never checked, not pinned).
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub sha256: String,
}

impl Origin {
    /// The origin a profile entry's `"gamebanana"` value names (`None`: none, or not one).
    #[must_use]
    pub fn of_entry(e: &crate::profile::Entry) -> Option<Self> {
        e.raw(KEY).and_then(|v| serde_json::from_str(v.get()).ok())
    }
}

/// The key of a profile entry that holds its [`Origin`].
pub const KEY: &str = "gamebanana";

/// One file of a mod on GameBanana.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct File {
    /// GameBanana's id of it.
    pub id: u64,
    /// Its name.
    pub name: String,
    /// Its size in bytes (0: not listed).
    pub size: u64,
    /// Its description.
    pub description: String,
    /// Its version.
    pub version: String,
    /// Whether GameBanana archived it (an older file, kept for who wants it).
    pub archived: bool,
}

impl File {
    /// Whether its name is one a mod is shared as: a `.zip`, `.rar`, `.7z` or `.lsmod`.
    #[must_use]
    pub fn installable(&self) -> bool {
        installable(&self.name)
    }

    /// What the ops say of it.
    #[must_use]
    pub fn json(&self) -> Value {
        json!({"file": self.id, "name": self.name, "size": self.size, "description": self.description,
               "version": self.version, "archived": self.archived, "installable": self.installable(),
               "url": download_url(self.id)})
    }
}

/// Whether a file named `name` is one a mod is shared as (by its extension; what it holds is read from its bytes).
#[must_use]
pub fn installable(name: &str) -> bool {
    !name.contains(['/', '\\', ':'])
        && name.rsplit_once('.').is_some_and(|(stem, ext)| {
            !stem.is_empty() && matches!(ext.to_ascii_lowercase().as_str(), "zip" | "rar" | "7z" | "lsmod")
        })
}

/// The name a file keeps from one upload to the next: GameBanana's own suffix (`_` and five hex digits, which it
/// adds to every file it stores) and the extension taken off, in lower case. `hero_manual_guarding_lb_35db6.zip`:
/// `hero_manual_guarding_lb`.
#[must_use]
pub fn upload_name(name: &str) -> String {
    let stem = name.rsplit_once('.').map_or(name, |(s, _)| s);
    let stem = match stem.rsplit_once('_') {
        Some((head, tail)) if !head.is_empty() && tail.len() == 5 && tail.bytes().all(|b| b.is_ascii_hexdigit()) => {
            head
        }
        _ => stem,
    };
    stem.to_ascii_lowercase()
}

/// One mod's page.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Details {
    /// Its id.
    pub id: u64,
    /// Its name.
    pub name: String,
    /// Who submitted it.
    pub author: String,
    /// Its version.
    pub version: String,
    /// Its category.
    pub category: String,
    /// Its description, as plain text paragraphs.
    pub description: String,
    /// Its licence, as plain text.
    pub licence: String,
    /// Its pictures' addresses (on `images.gamebanana.com`).
    pub pictures: Vec<String>,
    /// Whether GameBanana flags it as mature.
    pub mature: bool,
    /// Its files, archived ones among them.
    pub files: Vec<File>,
}

impl Details {
    /// The file `id` of the mod, when GameBanana still has it and has not archived it; else `not_found`.
    pub fn file(&self, id: u64) -> Result<&File, OpError> {
        self.files.iter().find(|f| f.id == id && !f.archived).ok_or_else(|| {
            OpError::new(
                "not_found",
                format!("{}: GameBanana no longer offers the file {id} of {} (it may be archived)", self.name, self.id),
            )
        })
    }

    /// The files that update the file `id` (named `name` when it was installed; empty: as the page names it), newest
    /// first, and whether that file is gone (archived or no longer listed). A mod's files are often variants of one
    /// another, not versions: a newer file is a later upload of the same file ([`upload_name`], a higher id), or,
    /// the file gone, the one file the mod offers in its place. Only files a mod is shared as count.
    #[must_use]
    pub fn updates_of(&self, id: u64, name: &str) -> (Vec<&File>, bool) {
        let gone = self.file(id).is_err();
        let name = if name.is_empty() { self.files.iter().find(|f| f.id == id).map_or("", |f| &f.name) } else { name };
        let current: Vec<&File> = self.files.iter().filter(|f| !f.archived && f.installable()).collect();
        let mut newer: Vec<&File> = if !name.is_empty() {
            let same = upload_name(name);
            current.iter().copied().filter(|f| f.id > id && upload_name(&f.name) == same).collect()
        } else {
            Vec::new()
        };
        if newer.is_empty() && gone && current.len() == 1 {
            newer = current;
        }
        newer.sort_by_key(|f| std::cmp::Reverse(f.id));
        (newer, gone)
    }

    /// What the `gamebanana_details` op answers.
    #[must_use]
    pub fn json(&self) -> Value {
        json!({"mod": self.id, "name": self.name, "author": self.author, "version": self.version,
               "category": self.category, "description": self.description, "licence": self.licence,
               "page": page_url(self.id), "pictures": self.pictures, "mature": self.mature,
               "files": self.files.iter().filter(|f| !f.archived).map(File::json).collect::<Vec<_>>()})
    }
}

/// A query string's value written as a URL takes it.
fn encode(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~') {
            out.push(char::from(b));
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// `base` with the query `pairs`.
fn with_query(base: &str, pairs: &[(&str, String)]) -> String {
    let q: Vec<String> = pairs.iter().map(|(k, v)| format!("{}={}", encode(k), encode(v))).collect();
    if q.is_empty() { base.to_owned() } else { format!("{base}?{}", q.join("&")) }
}

fn api_url(path: &str) -> String {
    format!("https://{HOST}/apiv11/{path}")
}

/// The address a page of the browse list (`text` empty) or of a search asks for.
fn browse_url(text: &str, sort: Sort, page: u32) -> String {
    let mut pairs =
        vec![("_sModelName", "Mod".to_owned()), ("_nPerpage", PAGE_SIZE.to_string()), ("_nPage", page.to_string())];
    let path = if !text.is_empty() {
        pairs.push(("_idGameRow", GAME_ID.to_string()));
        pairs.push(("_sSearchString", text.to_owned()));
        pairs.push(("_sOrder", sort.search_order().to_owned()));
        "Util/Search/Results".to_owned()
    } else if let Some(order) = sort.browse_sort() {
        pairs.push(("_aFilters[Generic_Game]", GAME_ID.to_string()));
        pairs.push(("_sSort", order.to_owned()));
        "Mod/Index".to_owned()
    } else {
        format!("Game/{GAME_ID}/Subfeed")
    };
    with_query(&api_url(&path), &pairs)
}

/// The item data address that gives the files of the mods `ids`.
fn files_url(ids: &[u64]) -> String {
    let mut pairs = vec![("return_keys", "1".to_owned()), ("format", "json_min".to_owned())];
    for id in ids {
        pairs.push(("itemtype[]", "Mod".to_owned()));
        pairs.push(("itemid[]", id.to_string()));
        pairs.push(("fields[]", "Url().sProfileUrl(),Files().aFiles()".to_owned()));
    }
    with_query(ITEM_API, &pairs)
}

/// An answer of GameBanana's API read as `T` (`None`: an empty answer, which a search with no match is).
fn json_of<T: serde::de::DeserializeOwned>(bytes: &[u8]) -> Result<Option<T>, OpError> {
    if bytes.iter().all(u8::is_ascii_whitespace) {
        return Ok(None);
    }
    serde_json::from_slice(bytes)
        .map(Some)
        .map_err(|e| OpError::new("failed", format!("GameBanana sent an answer that can't be read: {e}")))
}

fn get<T: serde::de::DeserializeOwned>(net: &dyn Net, url: &str, watch: &Watch<'_>) -> Result<Option<T>, OpError> {
    let bytes = net.get(url, JSON_MAX, watch).map_err(crate::sources::net_error)?;
    json_of(&bytes)
}

/// GameBanana flags mature mods with content ratings, or a visibility other than `show`.
fn mature(rated: bool, visibility: Option<&str>) -> bool {
    rated || visibility.is_some_and(|v| v != "show")
}

/// A page of the game's mods: the browse list (`text` empty, mature mods left out) or a search (they are found, and
/// flagged), in the order `sort`, page `page` from 1. `{mods: [{mod, name, author, version, page, preview, install,
/// mature}], page, has_next}`; `install` says what the mod's current files are: `"single"` (one, of an installable
/// name), `"multiple"` (a choice), `"none"`, `"unsupported"` (one, of another kind) or `"unknown"` (the files could not
/// be read: the mod's own page has them).
pub fn search(net: &dyn Net, text: &str, sort: Sort, page: u32, watch: &Watch<'_>) -> Result<Value, OpError> {
    let text = text.trim();
    let page = page.max(1);
    let searching = !text.is_empty();
    let Some(feed) = get::<Feed>(net, &browse_url(text, sort, page), watch)? else {
        return Ok(json!({"mods": [], "page": page, "has_next": false}));
    };
    let mods: Vec<Submission> = feed
        .mods
        .into_iter()
        .filter(|m| {
            m.kind == "Mod"
                && (searching || !mature(m.rated, m.visibility.as_deref()))
                && m.game.as_ref().map_or(!searching, |g| g.id == GAME_ID)
        })
        .take(PAGE_SIZE)
        .collect();
    let ids: Vec<u64> = mods.iter().map(|m| m.id).collect();
    // (the feed has no files: one request for the page's; one that fails leaves each mod's page to say)
    let mut choices = if ids.is_empty() {
        BTreeMap::new()
    } else {
        match get::<Vec<Value>>(net, &files_url(&ids), watch) {
            Err(e) if e.code == "cancelled" => return Err(e),
            got => got.ok().flatten().map(file_choices).unwrap_or_default(),
        }
    };
    let rows: Vec<Value> = mods
        .into_iter()
        .map(|m| {
            json!({"mod": m.id, "name": clean(&m.name, 200), "author": m.author.map(|a| clean(&a.name, 200)),
                   "version": clean(m.version.as_deref().unwrap_or_default(), 64), "page": page_url(m.id),
                   "preview": m.preview.as_ref().and_then(Media::first),
                   "install": choices.remove(&m.id).unwrap_or("unknown"),
                   "mature": mature(m.rated, m.visibility.as_deref())})
        })
        .collect();
    Ok(json!({"mods": rows, "page": page, "has_next": !feed.meta.complete}))
}

/// Each mod's install choice from the item data's rows.
fn file_choices(rows: Vec<Value>) -> BTreeMap<u64, &'static str> {
    rows.into_iter().filter_map(|row| serde_json::from_value::<FileListing>(row).ok()?.choice()).collect()
}

/// The mod `id`'s page: `not_found` when GameBanana has it not, or it is not one of this game's.
pub fn details(net: &dyn Net, id: u64, watch: &Watch<'_>) -> Result<Details, OpError> {
    let gone = || OpError::new("not_found", format!("GameBanana does not list the mod {id}"));
    let p = get::<Profile>(net, &api_url(&format!("Mod/{id}/ProfilePage")), watch)?.ok_or_else(gone)?;
    if p.id != id || p.game.as_ref().is_none_or(|g| g.id != GAME_ID) {
        return Err(OpError::new("not_found", format!("GameBanana's mod {id} is not one of this game's")));
    }
    Ok(Details {
        id,
        name: clean(&p.name, 200),
        author: p.author.map(|a| clean(&a.name, 200)).unwrap_or_default(),
        version: clean(p.version.as_deref().unwrap_or_default(), 64),
        category: p.category.map(|c| clean(&c.name, 200)).unwrap_or_default(),
        description: plain_text(p.description.as_deref().unwrap_or_default()),
        licence: plain_text(p.licence.as_deref().unwrap_or_default()),
        pictures: p.preview.as_ref().map(Media::all).unwrap_or_default(),
        mature: mature(p.rated, p.visibility.as_deref()),
        files: p
            .files
            .into_iter()
            .map(|f| File {
                id: f.id,
                // (shown in a terminal, the progress and errors: no control or invisible formatting character)
                name: clean(&f.name, 255).replace('\n', " "),
                size: f.size,
                description: clean(f.description.as_deref().unwrap_or_default(), 2000),
                version: clean(f.version.as_deref().unwrap_or_default(), 64),
                archived: f.archived,
            })
            .collect(),
    })
}

/// Whether `c` is a control character or an invisible one that changes how text around it shows (direction marks,
/// overrides and isolates, zero-width characters, line and paragraph separators, a soft hyphen).
#[must_use]
pub fn hidden(c: char) -> bool {
    c.is_control()
        || matches!(c, '\u{00AD}' | '\u{061C}' | '\u{180E}' | '\u{200B}'..='\u{200F}' | '\u{202A}'..='\u{202E}'
            | '\u{2028}' | '\u{2029}' | '\u{2060}'..='\u{2064}' | '\u{2066}'..='\u{2069}' | '\u{FEFF}'
            | '\u{FFF9}'..='\u{FFFB}')
}

/// A name from a file or a site as it may be shown (a terminal, a progress line, an error): each [`hidden`] character
/// written as its escape (`\u{202e}`), the rest as it is.
#[must_use]
pub fn shown(name: &str) -> String {
    let mut out = String::with_capacity(name.len());
    for c in name.chars() {
        if hidden(c) {
            out.extend(c.escape_unicode());
        } else {
            out.push(c);
        }
    }
    out
}

/// A text with its control and invisible formatting characters taken out, a line a paragraph, at most `max`
/// characters.
fn clean(text: &str, max: usize) -> String {
    let text: String =
        text.replace("\r\n", "\n").replace('\r', "\n").chars().filter(|c| *c == '\n' || !hidden(*c)).collect();
    let text = text.lines().map(str::trim).filter(|l| !l.is_empty()).collect::<Vec<_>>().join("\n");
    match text.char_indices().nth(max) {
        Some((end, _)) => format!("{}…", &text[..end]),
        None => text,
    }
}

/// GameBanana's HTML as plain text: its words, a paragraph for each block (`p`, `br`, `div`, `li`, a heading...), what
/// a script, style, template, frame or SVG holds left out, the common entities read.
#[must_use]
pub fn plain_text(html: &str) -> String {
    let mut text = String::new();
    let mut hidden: Option<String> = None;
    let mut rest = html;
    while let Some(lt) = rest.find('<') {
        if hidden.is_none() {
            text.push_str(&entities(&rest[..lt]));
        }
        let after = &rest[lt + 1..];
        let Some(gt) = after.find('>') else {
            rest = "";
            break;
        };
        let tag = &after[..gt];
        rest = &after[gt + 1..];
        let closing = tag.starts_with('/');
        let name: String = tag
            .trim_start_matches('/')
            .chars()
            .take_while(|c| c.is_ascii_alphanumeric())
            .collect::<String>()
            .to_ascii_lowercase();
        let self_closing = tag.ends_with('/');
        match &hidden {
            Some(h) if closing && *h == name => hidden = None,
            Some(_) => {}
            None if !closing
                && !self_closing
                && matches!(name.as_str(), "script" | "style" | "template" | "iframe" | "svg") =>
            {
                hidden = Some(name);
            }
            None if block(&name) => text.push('\n'),
            None => {}
        }
    }
    if hidden.is_none() {
        text.push_str(&entities(rest));
    }
    let text = clean(&text, TEXT_MAX);
    text.lines().map(|l| l.split_whitespace().collect::<Vec<_>>().join(" ")).collect::<Vec<_>>().join("\n\n")
}

fn block(name: &str) -> bool {
    matches!(
        name,
        "p" | "br" | "div" | "li" | "hr" | "blockquote" | "td" | "th" | "h1" | "h2" | "h3" | "h4" | "h5" | "h6"
    )
}

/// HTML's entities read: the named ones text uses most, and numbered ones.
fn entities(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut rest = s;
    while let Some(amp) = rest.find('&') {
        out.push_str(&rest[..amp]);
        let after = &rest[amp + 1..];
        // (an entity's name is short: only its first bytes looked at, never the rest of the text for each `&`)
        let end = after.as_bytes().iter().take(11).position(|&b| b == b';');
        let Some(end) = end else {
            out.push('&');
            rest = after;
            continue;
        };
        let name = &after[..end];
        let c = match name {
            "amp" => Some('&'),
            "lt" => Some('<'),
            "gt" => Some('>'),
            "quot" => Some('"'),
            "apos" | "#39" => Some('\''),
            "nbsp" => Some(' '),
            n if n.starts_with("#x") || n.starts_with("#X") => {
                u32::from_str_radix(&n[2..], 16).ok().and_then(char::from_u32)
            }
            n if n.starts_with('#') => n[1..].parse().ok().and_then(char::from_u32),
            _ => None,
        };
        match c {
            Some(c) => {
                out.push(c);
                rest = &after[end + 1..];
            }
            None => {
                out.push('&');
                rest = after;
            }
        }
    }
    out.push_str(rest);
    out
}

#[derive(Deserialize)]
struct Game {
    #[serde(rename = "_idRow")]
    id: u64,
}

#[derive(Deserialize)]
struct Feed {
    #[serde(rename = "_aRecords", default)]
    mods: Vec<Submission>,
    #[serde(rename = "_aMetadata")]
    meta: Metadata,
}

#[derive(Deserialize)]
struct Metadata {
    #[serde(rename = "_bIsComplete", default)]
    complete: bool,
}

#[derive(Deserialize)]
struct Submission {
    #[serde(rename = "_idRow")]
    id: u64,
    #[serde(rename = "_sName")]
    name: String,
    #[serde(rename = "_sModelName")]
    kind: String,
    #[serde(rename = "_aGame")]
    game: Option<Game>,
    #[serde(rename = "_bHasContentRatings", default)]
    rated: bool,
    #[serde(rename = "_sInitialVisibility")]
    visibility: Option<String>,
    #[serde(rename = "_aSubmitter")]
    author: Option<Named>,
    #[serde(rename = "_sVersion")]
    version: Option<String>,
    #[serde(rename = "_aPreviewMedia")]
    preview: Option<Media>,
}

#[derive(Deserialize)]
struct Named {
    #[serde(rename = "_sName")]
    name: String,
}

#[derive(Deserialize)]
struct Profile {
    #[serde(rename = "_idRow")]
    id: u64,
    #[serde(rename = "_sName")]
    name: String,
    #[serde(rename = "_aGame")]
    game: Option<Game>,
    #[serde(rename = "_aFiles", default)]
    files: Vec<ReleaseFile>,
    #[serde(rename = "_aSubmitter")]
    author: Option<Named>,
    #[serde(rename = "_sVersion")]
    version: Option<String>,
    #[serde(rename = "_aCategory")]
    category: Option<Named>,
    #[serde(rename = "_sText")]
    description: Option<String>,
    #[serde(rename = "_sLicense")]
    licence: Option<String>,
    #[serde(rename = "_aPreviewMedia")]
    preview: Option<Media>,
    #[serde(rename = "_bHasContentRatings", default)]
    rated: bool,
    #[serde(rename = "_sInitialVisibility")]
    visibility: Option<String>,
}

#[derive(Deserialize)]
struct ReleaseFile {
    #[serde(rename = "_idRow")]
    id: u64,
    #[serde(rename = "_sFile")]
    name: String,
    /// 0 when GameBanana leaves it out or sends null.
    #[serde(rename = "_nFilesize", default, deserialize_with = "size_or_unknown")]
    size: u64,
    #[serde(rename = "_sDescription")]
    description: Option<String>,
    #[serde(rename = "_sVersion")]
    version: Option<String>,
    #[serde(rename = "_bIsArchived", default)]
    archived: bool,
}

fn size_or_unknown<'de, D: serde::Deserializer<'de>>(d: D) -> Result<u64, D::Error> {
    Ok(Option::<u64>::deserialize(d)?.unwrap_or(0))
}

#[derive(Deserialize)]
struct FileListing {
    #[serde(rename = "Url().sProfileUrl()")]
    page: Option<String>,
    #[serde(rename = "Files().aFiles()")]
    files: Option<FileList>,
}

#[derive(Deserialize)]
#[serde(untagged)]
enum FileList {
    ById(BTreeMap<String, ReleaseFile>),
    Array(Vec<ReleaseFile>),
}

impl FileListing {
    fn choice(self) -> Option<(u64, &'static str)> {
        let id = self.page?.strip_prefix(&format!("https://{HOST}/mods/"))?.parse().ok()?;
        let files: Vec<ReleaseFile> = match self.files? {
            FileList::ById(f) => f.into_values().collect(),
            FileList::Array(f) => f,
        };
        let current: Vec<&ReleaseFile> = files.iter().filter(|f| !f.archived).collect();
        Some((
            id,
            match current.as_slice() {
                [] => "none",
                [one] if installable(&one.name) => "single",
                [_] => "unsupported",
                _ => "multiple",
            },
        ))
    }
}

#[derive(Deserialize)]
struct Media {
    #[serde(rename = "_aImages")]
    images: Option<Vec<Picture>>,
}

impl Media {
    fn first(&self) -> Option<String> {
        self.images.as_ref()?.iter().find_map(Picture::url)
    }

    fn all(&self) -> Vec<String> {
        self.images.iter().flatten().filter_map(Picture::url).take(16).collect()
    }
}

#[derive(Deserialize)]
struct Picture {
    #[serde(rename = "_sBaseUrl")]
    base: Option<String>,
    #[serde(rename = "_sFile")]
    original: Option<String>,
    #[serde(rename = "_sFile100")]
    small: Option<String>,
    #[serde(rename = "_sFile220")]
    standard: Option<String>,
    #[serde(rename = "_sFile530")]
    large: Option<String>,
}

impl Picture {
    /// Its address, on GameBanana's picture host only: its base (`https://images.gamebanana.com/img/...`, no query) and
    /// a file name of letters, digits, `.`, `_` and `-` (the larger first).
    fn url(&self) -> Option<String> {
        let base = self.base.as_deref()?.trim_end_matches('/');
        let path = base.strip_prefix(&format!("https://{IMAGE_HOST}/"))?;
        if !path.starts_with("img/")
            || path.split('/').any(|p| matches!(p, "" | "." | ".."))
            || !path.bytes().all(|c| c.is_ascii_alphanumeric() || b"._-/".contains(&c))
        {
            return None;
        }
        let name = [&self.large, &self.standard, &self.small, &self.original].into_iter().flatten().find(|n| {
            !matches!(n.as_str(), "" | "." | "..")
                && n.bytes().all(|c| c.is_ascii_alphanumeric() || b"._-".contains(&c))
        })?;
        Some(format!("{base}/{name}"))
    }
}

#[cfg(test)]
#[path = "gamebanana/tests.rs"]
pub(crate) mod tests;
