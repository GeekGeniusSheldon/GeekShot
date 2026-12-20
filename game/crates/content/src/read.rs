//! Facts read from the game's data for `content.read` (Modding API spec 9.3): a row of one of the game's tables by its
//! key, a whole BYML document, a map's placements, what a map's picture shows of the world, and a text of a message
//! file by its label, as plain values. Ported from `host/mod_read.c` and `mod_read.h` (the map pictures are
//! Longshot's own).
//!
//! The bytes may come from a mod (a table or a text archive it serves whole), so nothing in them is trusted: every
//! offset is checked against the bytes, containers nest at most [`DEPTH`] deep and a value's JSON is at most [`JSON`]
//! bytes. The documents are read in place, with no tree: a table of a hundred thousand rows costs its bytes and an
//! index.
//!
//! **A table** (`RSDB/<table>.Product.<n>.rstbl.byml.zs`, decompressed) is a BYML document whose root is an array of
//! dictionaries, each with its key in `"__RowId"` (a string). The rows are indexed once, sorted by key in byte order
//! (the game's own are sorted so; a mod's file need not be), so a lookup is a binary search.
//!
//! **A value as JSON**: a dictionary an object (its keys as the document has them), an array an array, a string, a
//! bool and a null as they are, an int, a uint and a float as numbers (a float to 9 significant digits, a double to 17,
//! as C's `%.9g` and `%.17g` write them; NaN and the infinities `null`), a 64-bit int or uint as a number while it is
//! within 2^53 and as its decimal text past it, a hash map an object keyed by the hash's decimal text, and a binary
//! null. A string that is not UTF-8 has U+FFFD (written `\ufffd`) for each byte that is not. The output is byte for
//! byte the C's.
//!
//! **A text** (`Mals/<code>.Product.<n>.sarc.zs`, decompressed: a SARC of message files): the label's text as plain
//! UTF-8, the game's control tags left out, up to its terminator; or with its tags as a text with tags.

use crate::bin::utf8_at;
use crate::byml;
use crate::json::{self, fmt_g};
use crate::text::{Encoding, Msbt, MsbtError, Tags, tags};

/// Containers inside each other, at most, in a value made JSON.
pub const DEPTH: usize = 64;
/// Bytes of one row's (or document's, or placement's) JSON, at most.
pub const JSON: usize = 256 * 1024;
/// Rows of a table, at most.
pub const ROWS: usize = 1 << 20;
/// Bytes of a map file's placements as JSON, at most.
pub const PLACEMENTS_JSON: usize = 8 << 20;
/// Message files a [`Texts`] keeps read; past it, the oldest is read again when asked.
pub const TEXT_FILES: usize = 32;

/// Why a fact could not be read. Each message is the C's.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum ReadError {
    /// No `"BY"`/`"YB"` header.
    #[error("not a BYML document")]
    NotByml,
    /// A version outside 2 to 7.
    #[error("a BYML version this does not read")]
    Version,
    /// The key or string table is not one, or lies outside the file.
    #[error("its key or string table is broken")]
    Tables,
    /// A table whose root is not an array.
    #[error("its root is not an array of rows")]
    NotRows,
    /// A table's array of rows past the file's end, or over [`ROWS`].
    #[error("its array of rows does not fit")]
    RowsDoNotFit,
    /// A row over [`JSON`] bytes as JSON.
    #[error("the row is over 256 KiB as JSON")]
    RowTooLarge,
    /// A row with an offset outside the file, or nested deeper than [`DEPTH`].
    #[error("the row is broken or nested too deep")]
    RowBroken,
    /// A document whose root is not an array or a dictionary.
    #[error("its root is no container")]
    NoContainer,
    /// A document over its limit as JSON (`limited`: a limit the caller gave, else [`JSON`]).
    #[error("{}", doc_too_large(.limited))]
    DocTooLarge {
        /// Whether the limit was the caller's.
        limited: bool,
    },
    /// A document with an offset outside the file, or nested too deep.
    #[error("it is broken or nested too deep")]
    DocBroken,
    /// A placements file without its `Actors` array.
    #[error("it has no Actors array")]
    NoActors,
    /// A placements file whose `Actors` array lies outside it.
    #[error("its Actors array is broken")]
    ActorsBroken,
    /// A placement with an offset outside the file, or nested too deep.
    #[error("a placement is broken or nested too deep")]
    PlacementBroken,
    /// One placement over [`JSON`] bytes as JSON (when read in parts).
    #[error("a placement is over 256 KiB as JSON")]
    PlacementTooLarge,
    /// The placements over [`PLACEMENTS_JSON`] bytes as JSON.
    #[error("its placements are over 8 MiB as JSON")]
    PlacementsTooLarge,
    /// A map screen's file without its list (`MapMenuParamArray`, `MapCaptureParamArray`), or one that lies outside it.
    #[error("it has no list of maps")]
    NoMapList,
    /// A maps file whose root is not a dictionary of pages.
    #[error("its root is not a dictionary of map pages")]
    NoMapPages,
    /// A map page whose read takes more than [`MAP_STEPS`] steps.
    #[error("the page takes more than 4 Mi steps to read")]
    MapPageTooLong,
    /// A text archive that is not a SARC.
    #[error("not a SARC archive")]
    NotSarc,
    /// A text archive whose members lie outside it.
    #[error("the text archive is broken")]
    ArchiveBroken,
    /// A message file that does not read.
    #[error("{0}")]
    Msbt(#[from] MsbtError),
}

/// [`ReadError::DocTooLarge`]'s message.
fn doc_too_large(limited: &bool) -> &'static str {
    if *limited { "it is too large as JSON" } else { "it is over 256 KiB as JSON" }
}

// ---- a BYML document's bytes, read in place

/// Where a document's tables are.
#[derive(Debug, Clone, Copy)]
struct Header {
    be: bool,
    keys: u32,
    strs: u32,
    nkeys: u32,
    nstrs: u32,
}

#[derive(Clone, Copy)]
struct Doc<'a> {
    d: &'a [u8],
    h: Header,
}

impl<'a> Doc<'a> {
    /// The document over `d`, and its root's offset (0: none).
    fn open(d: &'a [u8]) -> Result<(Doc<'a>, u32), ReadError> {
        let byml::Head { be, version, keys, strs, root } = byml::Head::of(d).ok_or(ReadError::NotByml)?;
        if !byml::Head::VERSIONS.contains(&version) {
            return Err(ReadError::Version);
        }
        let nkeys = byml::table_count(d, be, keys).map_err(|_| ReadError::Tables)?;
        let nstrs = byml::table_count(d, be, strs).map_err(|_| ReadError::Tables)?;
        Ok((Doc { d, h: Header { be, keys, strs, nkeys, nstrs } }, root))
    }

    /// `bytes` bytes at `o` in the document's byte order (the caller checked they are inside).
    fn rd(&self, o: usize, bytes: usize) -> u32 {
        byml::uint(self.d, self.h.be, o, bytes)
    }
    fn rd64(&self, o: usize) -> u64 {
        byml::uint64(self.d, self.h.be, o)
    }
    fn fits(&self, o: usize, len: usize) -> bool {
        o <= self.d.len() && len <= self.d.len() - o
    }

    /// Where string `i` of the table at `off` lies in the document, without looking for its end: its start and the
    /// bytes to the next string's. `None` when it is not one.
    fn table_raw(&self, off: u32, count: u32, i: u32) -> Option<(usize, usize)> {
        if off == 0 || i >= count {
            return None;
        }
        let (off, i) = (off as usize, i as usize);
        let (a, b) = (self.rd(off + 4 + 4 * i, 4) as usize, self.rd(off + 4 + 4 * (i + 1), 4) as usize);
        if a > b || !self.fits(off + a, b - a) {
            return None;
        }
        Some((off + a, b - a))
    }
    /// Where string `i` of the table at `off` is in the document (its start and length, without its NUL), `None`
    /// when it is not one.
    fn table_span(&self, off: u32, count: u32, i: u32) -> Option<(usize, usize)> {
        let (at, span) = self.table_raw(off, count, i)?;
        let z = self.d[at..at + span].iter().position(|&c| c == 0)?;
        Some((at, z))
    }
    /// The bytes looked at to see that every key of the key table ends (a NUL before the next key's start), each
    /// key's once and no more than `budget` in all: [`Fail::Broken`] for a key without its end, [`Fail::TooLarge`]
    /// when the budget runs out first (a search never goes past it).
    fn keys_end(&self, budget: usize) -> Result<usize, Fail> {
        let mut looked = 0usize;
        for i in 0..self.h.nkeys {
            let (at, span) = self.table_raw(self.h.keys, self.h.nkeys, i).ok_or(Fail::Broken)?;
            let room = span.min(budget - looked);
            match self.d[at..at + room].iter().position(|&c| c == 0) {
                Some(z) => looked += z + 1,
                None if room < span => return Err(Fail::TooLarge),
                None => return Err(Fail::Broken),
            }
        }
        Ok(looked)
    }
    /// Whether key `i` is `key`: compared no further than `key`'s bytes and the NUL after them, so a long key is
    /// never scanned for its end. Exact only in a document whose keys all end ([`Doc::keys_end`]): a key without its
    /// end that starts with `key` is not `key` here. `None` when `i` is no key of the table.
    fn key_is(&self, i: u32, key: &[u8]) -> Option<bool> {
        let (at, span) = self.table_raw(self.h.keys, self.h.nkeys, i)?;
        Some(span > key.len() && &self.d[at..at + key.len()] == key && self.d[at + key.len()] == 0)
    }
    /// String `i`'s place ([`Doc::table_raw`]), without looking for its end.
    fn string_raw(&self, i: u32) -> Option<(usize, usize)> {
        self.table_raw(self.h.strs, self.h.nstrs, i)
    }
    /// String `i` of the table at `off`.
    fn table_str(&self, off: u32, count: u32, i: u32) -> Option<&'a [u8]> {
        self.table_span(off, count, i).map(|(at, len)| &self.d[at..at + len])
    }
    fn key(&self, i: u32) -> Option<&'a [u8]> {
        self.table_str(self.h.keys, self.h.nkeys, i)
    }
    fn string(&self, i: u32) -> Option<&'a [u8]> {
        self.table_str(self.h.strs, self.h.nstrs, i)
    }

    /// The value of `key` in the dictionary at `off`: its type and value word.
    fn dict_get(&self, off: u32, key: &[u8]) -> Option<(u8, u32)> {
        let off = off as usize;
        if !self.fits(off, 4) || self.d[off] != 0xC1 {
            return None;
        }
        let n = self.rd(off + 1, 3) as usize;
        if !self.fits(off + 4, n * 8) {
            return None;
        }
        let e = (0..n).map(|i| off + 4 + 8 * i).find(|&e| self.key(self.rd(e, 3)) == Some(key))?;
        Some((self.d[e + 3], self.rd(e + 4, 4)))
    }

    /// The values of the dictionary at `off`, each its type and value word; none when it is no dictionary.
    fn dict_values(&self, off: u32) -> Vec<(u8, u32)> {
        let off = off as usize;
        if !self.fits(off, 4) || self.d[off] != 0xC1 {
            return Vec::new();
        }
        let n = self.rd(off + 1, 3) as usize;
        if !self.fits(off + 4, n * 8) {
            return Vec::new();
        }
        (0..n).map(|i| off + 4 + 8 * i).map(|e| (self.d[e + 3], self.rd(e + 4, 4))).collect()
    }
}

// ---- JSON out

/// How making JSON stopped.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Fail {
    TooLarge,
    Broken,
}

/// JSON being made, at most `limit` bytes.
struct Out {
    b: String,
    limit: usize,
    failed: Option<Fail>,
    /// The steps a read that counts them has taken ([`spend`], [`entry_is`]): an entry looked at and its key's
    /// bytes compared, an item of a list or an array.
    steps: usize,
    /// It stopped past [`MAP_STEPS`] of them.
    overrun: bool,
}

impl Out {
    fn new(limit: usize) -> Out {
        Out { b: String::new(), limit, failed: None, steps: 0, overrun: false }
    }
    fn put(&mut self, s: &str) {
        if self.failed.is_some() {
            return;
        }
        if self.b.len() + s.len() > self.limit {
            self.failed = Some(Fail::TooLarge);
            return;
        }
        self.b.push_str(s);
    }
    fn fail(&mut self) {
        self.failed = Some(Fail::Broken);
    }
    fn str(&mut self, s: &[u8]) {
        // (its JSON is at least its bytes and two quotes: one past the limit is never escaped)
        if self.failed.is_none() && self.b.len() + s.len() + 2 > self.limit {
            self.failed = Some(Fail::TooLarge);
        }
        if self.failed.is_some() {
            return;
        }
        let q = json_string(s);
        self.put(&q);
    }
}

/// The texture of an item's icon in the RomFS (`UI/Tex/Icon/<actor>.bntx.zs`): what `content.read.item`'s `icon`
/// checks is served.
#[must_use]
pub fn item_icon_file(actor: &str) -> String {
    format!("UI/Tex/Icon/{actor}.bntx.zs")
}

/// What `content.read.item` answers, as JSON text: `{ name, icon, alias, bundle }` (null where `None`).
#[must_use]
pub fn item_json(name: Option<&str>, icon: Option<&str>, alias: Option<&str>, bundle: &[String]) -> String {
    let s = |v: Option<&str>| v.map_or_else(|| "null".to_owned(), |t| json_string(t.as_bytes()));
    let list: Vec<String> = bundle.iter().map(|b| json_string(b.as_bytes())).collect();
    format!("{{\"name\":{},\"icon\":{},\"alias\":{},\"bundle\":[{}]}}", s(name), s(icon), s(alias), list.join(","))
}

/// `s` as a JSON string: `"` and `\` escaped, a control character as `\u00xx`, each byte that does not start a UTF-8
/// sequence as the escape `\ufffd` (the C's `put_str`), everything else as it is.
#[must_use]
pub fn json_string(s: &[u8]) -> String {
    json::string(s, json::Escapes::Unicode)
}

const TWO53: f64 = 9_007_199_254_740_992.0;

fn put_double(o: &mut Out, v: f64, digits: usize) {
    if v.is_finite() { o.put(&fmt_g(v, digits)) } else { o.put("null") }
}
fn put_i64(o: &mut Out, v: i64) {
    let x = v as f64;
    if x > TWO53 || x < -TWO53 { o.put(&format!("\"{v}\"")) } else { o.put(&v.to_string()) }
}
fn put_u64(o: &mut Out, v: u64) {
    if v as f64 > TWO53 { o.put(&format!("\"{v}\"")) } else { o.put(&v.to_string()) }
}

fn container(x: &Doc<'_>, o: &mut Out, off: u32, depth: usize) {
    let off = off as usize;
    if depth >= DEPTH || !x.fits(off, 4) {
        return o.fail();
    }
    let t = x.d[off];
    let n = x.rd(off + 1, 3) as usize;
    match t {
        0xC0 => {
            // (an array: the types, padded to 4, then the values)
            let vals = off + 4 + ((n + 3) & !3);
            if !x.fits(off + 4, n) || !x.fits(vals, n * 4) {
                return o.fail();
            }
            o.put("[");
            for i in 0..n {
                if o.failed.is_some() {
                    break;
                }
                if i > 0 {
                    o.put(",");
                }
                node(x, o, x.d[off + 4 + i], x.rd(vals + 4 * i, 4), depth + 1);
            }
            o.put("]");
        }
        0xC1 => {
            // (a dictionary: u24 key index, u8 type, u32 value)
            if !x.fits(off + 4, n * 8) {
                return o.fail();
            }
            o.put("{");
            for i in 0..n {
                if o.failed.is_some() {
                    break;
                }
                let e = off + 4 + 8 * i;
                let Some(k) = x.key(x.rd(e, 3)) else { return o.fail() };
                if i > 0 {
                    o.put(",");
                }
                o.str(k);
                o.put(":");
                node(x, o, x.d[e + 3], x.rd(e + 4, 4), depth + 1);
            }
            o.put("}");
        }
        0x20 | 0x21 => {
            // (a hash map: entries of a hash and a value, then the types)
            let hb = if t == 0x20 { 4 } else { 8 };
            let eb = hb + 4;
            let types = off + 4 + n * eb;
            if !x.fits(off + 4, n * eb) || !x.fits(types, n) {
                return o.fail();
            }
            o.put("{");
            for i in 0..n {
                if o.failed.is_some() {
                    break;
                }
                let e = off + 4 + eb * i;
                let k = if hb == 4 { u64::from(x.rd(e, 4)) } else { x.rd64(e) };
                if i > 0 {
                    o.put(",");
                }
                o.str(k.to_string().as_bytes());
                o.put(":");
                node(x, o, x.d[types + i], x.rd(e + hb, 4), depth + 1);
            }
            o.put("}");
        }
        _ => o.fail(),
    }
}

fn node(x: &Doc<'_>, o: &mut Out, t: u8, v: u32, depth: usize) {
    if o.failed.is_some() {
        return;
    }
    match t {
        0xA0 => match x.string(v) {
            Some(s) => o.str(s),
            None => o.fail(),
        },
        0xC0 | 0xC1 | 0x20 | 0x21 => container(x, o, v, depth),
        0xD0 => o.put(if v != 0 { "true" } else { "false" }),
        0xD1 => put_i64(o, i64::from(v as i32)),
        0xD2 => put_double(o, f64::from(f32::from_bits(v)), 9),
        0xD3 => put_u64(o, u64::from(v)),
        0xD4..=0xD6 => {
            if !x.fits(v as usize, 8) {
                return o.fail();
            }
            let b = x.rd64(v as usize);
            match t {
                0xD4 => put_i64(o, b as i64),
                0xD5 => put_u64(o, b),
                _ => put_double(o, f64::from_bits(b), 17),
            }
        }
        // (binary data: no value of play)
        0xFF | 0xA1 | 0xA2 => o.put("null"),
        _ => o.fail(),
    }
}

// ---- tables

/// One row of the index: its key's place in the document, and its dictionary's offset.
#[derive(Debug, Clone, Copy)]
struct Row {
    key: usize,
    len: usize,
    off: u32,
}

/// A table read for lookups: its document's bytes and an index of its rows by key.
#[derive(Debug, Clone)]
pub struct Table {
    data: Vec<u8>,
    h: Header,
    rows: Vec<Row>,
}

/// The index of `key` in the key table (sorted, in byte order: a binary search; a table out of order is looked
/// through), `None` when it has none.
fn key_index(x: &Doc<'_>, key: &[u8]) -> Option<u32> {
    let (mut lo, mut hi) = (0i64, i64::from(x.h.nkeys) - 1);
    while lo <= hi {
        let mid = (lo + hi) / 2;
        let m = x.key(mid as u32)?;
        match m.cmp(key) {
            std::cmp::Ordering::Equal => return Some(mid as u32),
            std::cmp::Ordering::Less => lo = mid + 1,
            std::cmp::Ordering::Greater => hi = mid - 1,
        }
    }
    (0..x.h.nkeys).find(|&i| x.key(i) == Some(key))
}

impl Table {
    /// A table over its document's bytes (decompressed), its rows indexed by `__RowId`. A row that is no dictionary,
    /// or has no string `__RowId`, is left out of the index.
    pub fn new(data: Vec<u8>) -> Result<Table, ReadError> {
        let (h, rows) = {
            let (x, root) = Doc::open(&data)?;
            let root = root as usize;
            if root == 0 || !x.fits(root, 4) || x.d[root] != 0xC0 {
                return Err(ReadError::NotRows);
            }
            let count = x.rd(root + 1, 3) as usize;
            let vals = root + 4 + ((count + 3) & !3);
            if count > ROWS || !x.fits(root + 4, count) || !x.fits(vals, count * 4) {
                return Err(ReadError::RowsDoNotFit);
            }
            let mut rows = Vec::new();
            if let Some(rowid) = key_index(&x, b"__RowId") {
                for i in 0..count {
                    let off = x.rd(vals + 4 * i, 4);
                    let o = off as usize;
                    if x.d[root + 4 + i] != 0xC1 || !x.fits(o, 4) || x.d[o] != 0xC1 {
                        continue;
                    }
                    let ne = x.rd(o + 1, 3) as usize;
                    if !x.fits(o + 4, ne * 8) {
                        continue;
                    }
                    // (the row's first __RowId entry: its string, or none)
                    if let Some(e) = (0..ne).map(|k| o + 4 + 8 * k).find(|&e| x.rd(e, 3) == rowid) {
                        let span =
                            if x.d[e + 3] == 0xA0 { x.table_span(x.h.strs, x.h.nstrs, x.rd(e + 4, 4)) } else { None };
                        if let Some((key, len)) = span {
                            rows.push(Row { key, len, off });
                        }
                    }
                }
            }
            (x.h, rows)
        };
        let mut t = Table { data, h, rows };
        let mut rows = std::mem::take(&mut t.rows);
        rows.sort_by(|a, b| t.key_of(a).cmp(t.key_of(b)));
        t.rows = rows;
        Ok(t)
    }

    fn doc(&self) -> Doc<'_> {
        Doc { d: &self.data, h: self.h }
    }
    fn key_of(&self, r: &Row) -> &[u8] {
        &self.data[r.key..r.key + r.len]
    }

    /// The row of `key` as JSON, `None` when the table has none.
    pub fn row(&self, key: &[u8]) -> Result<Option<String>, ReadError> {
        let Ok(i) = self.rows.binary_search_by(|r| self.key_of(r).cmp(key)) else { return Ok(None) };
        let mut o = Out::new(JSON);
        container(&self.doc(), &mut o, self.rows[i].off, 0);
        match o.failed {
            None => Ok(Some(o.b)),
            Some(Fail::TooLarge) => Err(ReadError::RowTooLarge),
            Some(Fail::Broken) => Err(ReadError::RowBroken),
        }
    }

    /// The string `field` of the row of `key`, read in place: `None` when the table has no such row or the row no
    /// such string. A row too large for [`Table::row`] still gives it; bytes that are no UTF-8 read as U+FFFD, as in
    /// its JSON.
    #[must_use]
    pub fn row_string(&self, key: &[u8], field: &[u8]) -> Option<String> {
        let i = self.rows.binary_search_by(|r| self.key_of(r).cmp(key)).ok()?;
        let x = self.doc();
        match x.dict_get(self.rows[i].off, field)? {
            (0xA0, v) => x.string(v).map(|s| String::from_utf8_lossy(s).into_owned()),
            _ => None,
        }
    }

    /// Whether the table has a row of `key` (its value not read).
    #[must_use]
    pub fn has(&self, key: &[u8]) -> bool {
        self.rows.binary_search_by(|r| self.key_of(r).cmp(key)).is_ok()
    }

    /// How many rows the index holds.
    #[must_use]
    pub fn rows(&self) -> usize {
        self.rows.len()
    }

    /// The key of row `i` (in the index's byte order), `None` past the end.
    #[must_use]
    pub fn key(&self, i: usize) -> Option<&[u8]> {
        self.rows.get(i).map(|r| self.key_of(r))
    }

    /// The bytes it holds: its document and index.
    #[must_use]
    pub fn bytes(&self) -> usize {
        self.data.len() + self.rows.len() * std::mem::size_of::<Row>()
    }
}

/// A whole BYML document whose root is a dictionary or an array (a component file), as JSON by the rules above, at
/// most [`JSON`] bytes.
pub fn doc_json(data: &[u8]) -> Result<String, ReadError> {
    doc_json_max(data, 0)
}

/// [`doc_json`] with the JSON at most `limit` bytes (0: [`JSON`]): `mod data`'s whole tables and flag list.
pub fn doc_json_max(data: &[u8], limit: usize) -> Result<String, ReadError> {
    let (x, root) = Doc::open(data)?;
    let r = root as usize;
    if r == 0 || !x.fits(r, 4) || (data[r] != 0xC0 && data[r] != 0xC1) {
        return Err(ReadError::NoContainer);
    }
    let mut o = Out::new(if limit == 0 { JSON } else { limit });
    container(&x, &mut o, root, 0);
    match o.failed {
        None => Ok(o.b),
        Some(Fail::TooLarge) => Err(ReadError::DocTooLarge { limited: limit != 0 }),
        Some(Fail::Broken) => Err(ReadError::DocBroken),
    }
}

// ---- a map's placements

/// Which placements of a map file to give, and what to say of each.
#[derive(Debug, Clone, Copy, Default)]
pub struct PlacementQuery<'q> {
    /// The layer each is given as (`"layer"`).
    pub layer: &'q str,
    /// The map's file in the RomFS, given as each one's `"file"` (which `content.change` names); `None` none.
    pub file: Option<&'q str>,
    /// Only those whose `Dynamic` has this key.
    pub param: Option<&'q str>,
    /// Only this actor's.
    pub actor: Option<&'q str>,
    /// Every one asked for or none: one of the actor's left out (no Hash, a Hash of 0, a Translate not three finite
    /// numbers; checked before `param`, so with it any of the actor's) fails the read ([`ReadError::PlacementBroken`]) rather than leaving the others one place up: a rank counted over them (the
    /// Progress catalogue's `@map:actor:rank`) would name another placement.
    pub whole: bool,
}

/// Whether [`placements_part`] reached the end of the file.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PartEnd {
    /// There are more: go on from the entry it says.
    More,
    /// The part is full: the next placement would take it past a value's [`JSON`] bytes (its brackets counted), so
    /// it starts the next part. Send this one and go on from the entry it says.
    Full,
    /// The file is done.
    Done,
}

/// A value of type `t` and word `v` as a finite number (an int, a uint, a float or a double); `None` for another
/// type, or one that is not finite.
fn number(x: &Doc<'_>, t: u8, v: u32) -> Option<f64> {
    let d = match t {
        0xD1 => f64::from(v as i32),
        0xD3 => f64::from(v),
        0xD2 => f64::from(f32::from_bits(v)),
        0xD4..=0xD6 if x.fits(v as usize, 8) => {
            let q = x.rd64(v as usize);
            match t {
                0xD4 => q as i64 as f64,
                0xD5 => q as f64,
                _ => f64::from_bits(q),
            }
        }
        _ => return None,
    };
    d.is_finite().then_some(d)
}

/// A placement's Translate, three finite numbers (ints, uints, floats or doubles), as `[x,y,z]`.
fn position(x: &Doc<'_>, off: u32) -> Option<String> {
    triple(x, off, 1.0)
}

/// Three finite numbers of a placement (its Translate, Rotate or Scale), each times `k`, as `[x,y,z]`. A scaled one (a
/// Rotate in degrees) is rounded to 1e-4, so a float32 pi reads 180, not 180.000005.
fn triple(x: &Doc<'_>, off: u32, k: f64) -> Option<String> {
    let off = off as usize;
    if !x.fits(off, 4 + 4 + 12) || x.d[off] != 0xC0 || x.rd(off + 1, 3) != 3 {
        return None;
    }
    let mut b = String::from("[");
    for i in 0..3 {
        let t = x.d[off + 4 + i];
        let d = number(x, t, x.rd(off + 8 + 4 * i, 4))?;
        let d = if k == 1.0 { d } else { (d * k * 1e4).round() / 1e4 + 0.0 };
        if !d.is_finite() {
            return None;
        }
        if i > 0 {
            b.push(',');
        }
        b.push_str(&fmt_g(d, if t == 0xD2 { 9 } else { 17 }));
    }
    b.push(']');
    Some(b)
}

/// Writes the nonzero destination ids in a placement's Links in the same hex form as its own id.
fn placement_links(x: &Doc<'_>, o: &mut Out, actor: u32) {
    let Some((0xC0, offset)) = x.dict_get(actor, b"Links") else { return };
    let offset = offset as usize;
    if !x.fits(offset, 4) || x.d[offset] != 0xC0 {
        return;
    }
    let count = x.rd(offset + 1, 3) as usize;
    let values = offset + 4 + ((count + 3) & !3);
    if !x.fits(offset + 4, count) || !x.fits(values, count * 4) {
        return;
    }
    let mut started = false;
    for i in 0..count {
        if o.failed.is_some() {
            return;
        }
        if x.d[offset + 4 + i] != 0xC1 {
            continue;
        }
        let Some((kind, value)) = x.dict_get(x.rd(values + 4 * i, 4), b"Dst") else { continue };
        let id = match kind {
            0xD4 | 0xD5 if x.fits(value as usize, 8) => x.rd64(value as usize),
            0xD1 | 0xD3 => u64::from(value),
            _ => continue,
        };
        if id == 0 {
            continue;
        }
        o.put(if started { "," } else { ",\"links\":[" });
        o.put(&format!("\"{id:016x}\""));
        started = true;
    }
    if started {
        o.put("]");
    }
}

/// A map's placements file (`Banc/.../<map>_Dynamic.bcett.byml`, decompressed: a dictionary whose `"Actors"` is an
/// array of dictionaries, each with `"Gyaml"` its actor, `"Hash"` its 64-bit placement id, `"Translate"` its position
/// and `"Dynamic"` its parameters) as members of a JSON array appended to `json`, from the Actors' entry `next` on,
/// until `json` holds `part` bytes or more (0: all of them, at most [`PLACEMENTS_JSON`] in all; else one placement at
/// most [`JSON`]). `next` is then the entry to go on from; `count` counts the members so far (each after the first
/// comma-separated).
///
/// Each is `{"id": 16 lower-case hex digits, "actor", "layer", "file" (when given), "name" (its Name string, when it
/// has one: a Gossip Stone's is its message's label), "position": [x, y, z], "rotation": its Rotate in degrees to 1e-4
/// ([0, 0, 0] without one, or when it is not three finite numbers), "scale": its Scale ([1, 1, 1] likewise), "params":
/// its Dynamic as JSON, {} without one, "links": linked placement ids when there are any}`. An actor without a Gyaml or a
/// Hash, with a Hash of 0, or with a Translate that is not three finite numbers is left out (a
/// [`PlacementQuery::whole`] read fails instead); one without a Translate is at [0, 0, 0]. On an error `json` holds what
/// was made before it.
pub fn placements_part(
    data: &[u8],
    q: &PlacementQuery<'_>,
    next: &mut u32,
    part: usize,
    json: &mut String,
    count: &mut usize,
) -> Result<PartEnd, ReadError> {
    let (x, root) = Doc::open(data)?;
    let actors = match x.dict_get(root, b"Actors") {
        Some((0xC0, a)) if x.fits(a as usize, 4) && x.d[a as usize] == 0xC0 => a as usize,
        _ => return Err(ReadError::NoActors),
    };
    let na = x.rd(actors + 1, 3) as usize;
    let vals = actors + 4 + ((na + 3) & !3);
    if !x.fits(actors + 4, na) || !x.fits(vals, na * 4) {
        return Err(ReadError::ActorsBroken);
    }
    let mut o = Out::new(if part > 0 { part + JSON + 1024 } else { PLACEMENTS_JSON });
    o.b = std::mem::take(json);
    let mut i = *next as usize;
    let mut full = false;
    while i < na && o.failed.is_none() && !(part > 0 && o.b.len() >= part) {
        let at = i;
        i += 1;
        if x.d[actors + 4 + at] != 0xC1 {
            continue;
        }
        let a = x.rd(vals + 4 * at, 4);
        let gyaml = match x.dict_get(a, b"Gyaml") {
            Some((0xA0, g)) => x.string(g),
            _ => None,
        };
        let Some(g) = gyaml else { continue };
        if q.actor.is_some_and(|want| want.as_bytes() != g) {
            continue;
        }
        // (one of those asked for left out: the read fails when it must be whole)
        let id = match x.dict_get(a, b"Hash") {
            Some((0xD4 | 0xD5, hv)) if x.fits(hv as usize, 8) => x.rd64(hv as usize),
            Some((0xD1 | 0xD3, hv)) => u64::from(hv),
            _ => 0,
        };
        // (0 is no placement's id: nothing names a check by it)
        let pos = match x.dict_get(a, b"Translate") {
            None => Some("[0,0,0]".to_owned()),
            Some((0xC0, tv)) => position(&x, tv),
            Some(_) => None,
        };
        let (true, Some(pos)) = (id != 0, pos) else {
            if q.whole {
                o.failed = Some(Fail::Broken);
            }
            continue;
        };
        let dynamic = x.dict_get(a, b"Dynamic").filter(|&(dt, _)| dt == 0xC1);
        if let Some(p) = q.param
            && !dynamic.is_some_and(|(_, dv)| x.dict_get(dv, p.as_bytes()).is_some())
        {
            continue;
        }
        let start = o.b.len();
        o.put(&format!("{}{{\"id\":\"{id:016x}\",\"actor\":", if *count > 0 { "," } else { "" }));
        o.str(g);
        o.put(",\"layer\":");
        o.str(q.layer.as_bytes());
        if let Some(f) = q.file {
            o.put(",\"file\":");
            o.str(f.as_bytes());
        }
        if let Some((0xA0, nv)) = x.dict_get(a, b"Name")
            && let Some(nm) = x.string(nv)
        {
            o.put(",\"name\":");
            o.str(nm);
        }
        o.put(",\"position\":");
        o.put(&pos);
        // (degrees, as place() takes them; the file keeps radians. A missing or broken one is the game's default.)
        let rot = match x.dict_get(a, b"Rotate") {
            Some((0xC0, rv)) => triple(&x, rv, 180.0 / std::f64::consts::PI),
            _ => None,
        };
        o.put(",\"rotation\":");
        o.put(rot.as_deref().unwrap_or("[0,0,0]"));
        let scale = match x.dict_get(a, b"Scale") {
            Some((0xC0, sv)) => triple(&x, sv, 1.0),
            _ => None,
        };
        o.put(",\"scale\":");
        o.put(scale.as_deref().unwrap_or("[1,1,1]"));
        placement_links(&x, &mut o, a);
        o.put(",\"params\":");
        match dynamic {
            Some((dt, dv)) => node(&x, &mut o, dt, dv, 1),
            None => o.put("{}"),
        }
        o.put("}");
        // (one placement: at most a value's size in a part of its own, its brackets counted; measured only when it
        // was written whole, its comma aside)
        if part > 0 && o.failed.is_none() && o.b.len() - start - usize::from(*count > 0) + 2 > JSON {
            o.failed = Some(Fail::TooLarge);
        }
        // (#4048: a part with others in it never goes past a value's bytes, its brackets counted: this placement
        // starts the next part instead)
        if part > 0 && o.failed.is_none() && *count > 0 && o.b.len() + 2 > JSON {
            o.b.truncate(start);
            i = at;
            full = true;
            break;
        }
        *count += 1;
    }
    *json = o.b;
    *next = i as u32;
    match o.failed {
        Some(Fail::Broken) => Err(ReadError::PlacementBroken),
        Some(Fail::TooLarge) if part > 0 => Err(ReadError::PlacementTooLarge),
        Some(Fail::TooLarge) => Err(ReadError::PlacementsTooLarge),
        None if full => Ok(PartEnd::Full),
        None if i < na => Ok(PartEnd::More),
        None => Ok(PartEnd::Done),
    }
}

/// All of a map file's placements (see [`placements_part`]), appended to `json`.
pub fn placements_json(
    data: &[u8],
    q: &PlacementQuery<'_>,
    json: &mut String,
    count: &mut usize,
) -> Result<(), ReadError> {
    let mut next = 0;
    placements_part(data, q, &mut next, 0, json, count).map(|_| ())
}

// ---- a map picture's place in the world

/// The map screen's places (a BYML file the RomFS serves as it is, not compressed): its root's `MapMenuParamArray`,
/// each entry a place, `LocationName` its name, `BancName` its maps (the child's, the adult's) and `TextureName` their
/// pictures in the same order (`UI/CustomTex/Map/Field/<name>.bntx.zs`), `ChangeBancInfo` (`[{ BancName }]`) the
/// maps that stand for one of them at times (an `_Alternative`).
pub const MAP_MENU_FILE: &str = "Game/MapMenuInfo/MapMenuInfo.game__ui__MapMenuInfo.bgyml";
/// The top-down captures the map screen's pictures were made by (not compressed): its root's `MapCaptureParamArray`,
/// entry for entry the places of [`MAP_MENU_FILE`], each with `CameraPos` (`{ X, Y, Z }`, the picture's middle in the
/// world) and `Height` (what the picture shows, metres: along Z an area's, across X a dungeon's), `IsDungeon` for a
/// dungeon's.
pub const MAP_CAPTURE_FILE: &str = "Game/MapCaptureInfo/MapCaptureInfo.game__MapCaptureInfo.bgyml";

/// The files the map picture `name` (a [`MapFrame`]'s `picture`, a [`MapFloor`]'s, `<Image map>`'s name) may be, as
/// the map screen reads it: an area's (`Field`), then a dungeon's (`Dungeon`, a floor's layers and the whole's).
#[must_use]
pub fn map_picture_files(name: &str) -> [String; 2] {
    [format!("UI/CustomTex/Map/Field/{name}.bntx.zs"), format!("UI/CustomTex/Map/Dungeon/{name}.bntx.zs")]
}

/// The floors a dungeon's map pictures may be of (`<dungeon>_<floor>_...`), top to bottom, as the map screen names them.
const FLOOR_NAMES: [&str; 18] =
    ["9F", "8F", "7F", "6F", "5F", "4F", "3F", "2F", "1F", "B1", "B2", "B3", "B4", "B5", "B6", "B7", "B8", "B9"];

/// One floor of a dungeon's map ([`dungeon_floors`]): its name (`3F`, `B1`) and its pictures, each `None` when the
/// game has none (names as `<Image map>` takes them); what the dungeon's map file says of it ([`floor_params`]).
#[derive(Debug, Clone, PartialEq)]
pub struct MapFloor {
    /// As the map screen names it: `3F`, `1F`, `B1`.
    pub name: String,
    /// The floor's ground (`<dungeon>_<floor>_Back`, a first state's `..._State00_Back`).
    pub back: Option<String>,
    /// Its rooms and walls over it (`<dungeon>_<floor>_Main`, or its first state's: `_State00_Main`, the first water
    /// level's `_Lv1_Main`, `_Lv1_State00_Main`).
    pub main: Option<String>,
    /// The height the floor starts at (its `TransY`), `None` when the file gives none.
    pub y: Option<f64>,
    /// The placements the map screen shows on it, by id.
    pub places: Vec<u64>,
    /// The dungeon's rooms on it (a room on several floors is on each), by index: a placement's room is its
    /// `DefaultDungeonRoomIndex`.
    pub rooms: Vec<u32>,
}

/// A dungeon's map pictures, read from which the game has (`has` the picture of that name, a [`map_picture_files`]
/// name): the whole dungeon's (`<dungeon>_All`, `None` when it has none) and its floors top to bottom, a floor being
/// one the game has a ground or a rooms picture of (their heights, places and rooms: [`floor_params`]).
pub fn dungeon_floors(dungeon: &str, has: impl Fn(&str) -> bool) -> (Option<String>, Vec<MapFloor>) {
    let first = |names: &[String]| names.iter().find(|n| has(n)).cloned();
    let all = first(&[format!("{dungeon}_All")]);
    let floors = FLOOR_NAMES
        .iter()
        .filter_map(|f| {
            let p = format!("{dungeon}_{f}");
            let back = first(&[format!("{p}_Back"), format!("{p}_State00_Back")]);
            let main = first(&[
                format!("{p}_Main"),
                format!("{p}_State00_Main"),
                format!("{p}_Lv1_Main"),
                format!("{p}_Lv1_State00_Main"),
            ]);
            (back.is_some() || main.is_some()).then(|| MapFloor {
                name: (*f).to_owned(),
                back,
                main,
                y: None,
                places: Vec::new(),
                rooms: Vec::new(),
            })
        })
        .collect();
    (all, floors)
}

/// The dungeons' maps (a BYML file, compressed): its root a dictionary by map name, a dungeon's `MinFloor` the number
/// of its lowest floor (0 is `1F`, -1 `B1`), `Floor` its floors from that one up, each with `TransY` and lists of what
/// its map shows on it (`TBox`, `CollectSign`, `Door`..., each item's `InstanceID` a placement's id), and `Room` its
/// rooms, each one's `Floor` the numbers of the floors it is on.
pub const MAP_PARAM_FILE: &str = "Banc/BancBasedResource/MapParam.byml.zs";
/// Master Quest's maps file, the game's add-on content's (`AoC1/`): the same file as [`MAP_PARAM_FILE`] with Master
/// Quest's dungeons' pages beside the normal quest's, each named as its map is (`InsideTheDekuTree_MQ`).
pub const MAP_PARAM_MQ_FILE: &str = "AoC1/Banc/BancBasedResource/MapParam.byml.zs";
/// The maps files a page is looked for in, in order: a page of both is the normal quest's ([`MAP_PARAM_FILE`]).
pub const MAP_PARAM_FILES: [&str; 2] = [MAP_PARAM_FILE, MAP_PARAM_MQ_FILE];

/// The floor the maps file numbers `n` (its `MinFloor` plus the floor's index), as the map screen names it: 0 is `1F`,
/// 8 `9F`, -1 `B1`, -9 `B9`; `None` past them.
fn floor_name(n: i64) -> Option<String> {
    match n {
        0..=8 => Some(format!("{}F", n + 1)),
        -9..=-1 => Some(format!("B{}", -n)),
        _ => None,
    }
}

/// What the dungeons' maps file (`data`, [`MAP_PARAM_FILE`]'s) says of `map`'s floors, put on `floors` (the floor the
/// file numbers N is the one named `<N + 1>F`, `B<-N>` below 0): each one's height, the placements its map shows and
/// its rooms. A floor the file does not give, or a map it does not name, is left as it is.
pub fn floor_params(data: &[u8], map: &str, floors: &mut [MapFloor]) -> Result<(), ReadError> {
    let (x, root) = Doc::open(data)?;
    let Some((0xC1, d)) = x.dict_get(root, map.as_bytes()) else { return Ok(()) };
    let num = |(t, v): (u8, u32)| number(&x, t, v);
    let lowest = x.dict_get(d, b"MinFloor").and_then(num).unwrap_or(0.0) as i64;
    let floor = |floors: &[MapFloor], n: i64| {
        let name = floor_name(n)?;
        floors.iter().position(|f| f.name == name)
    };
    // (an array's items; none when it is no array)
    let all = |(t, a): (u8, u32)| if t == 0xC0 { items(&x, a).unwrap_or_default() } else { Vec::new() };
    let list = |key: &[u8]| x.dict_get(d, key).map(all).unwrap_or_default();
    for (i, (t, f)) in list(b"Floor").into_iter().enumerate() {
        let Some(k) = floor(floors, lowest.saturating_add(i as i64)).filter(|_| t == 0xC1) else { continue };
        floors[k].y = x.dict_get(f, b"TransY").and_then(num);
        for (t, item) in x.dict_values(f).into_iter().flat_map(all) {
            let id = match x.dict_get(item, b"InstanceID").filter(|_| t == 0xC1) {
                Some((0xD4 | 0xD5, v)) if x.fits(v as usize, 8) => x.rd64(v as usize),
                Some((0xD1 | 0xD3, v)) => u64::from(v),
                _ => 0,
            };
            if id != 0 {
                floors[k].places.push(id);
            }
        }
    }
    for (r, (t, room)) in list(b"Room").into_iter().enumerate() {
        let on = x.dict_get(room, b"Floor").filter(|_| t == 0xC1).map(all).unwrap_or_default();
        for n in on.into_iter().filter_map(num) {
            if let Some(k) = floor(floors, n as i64) {
                floors[k].rooms.push(r as u32);
            }
        }
    }
    Ok(())
}

/// How opaque a map picture's pixel is at least to be part of the map drawn on it ([`drawn_part`]): the soft glow
/// round an area's map, more see-through, is left out.
const DRAWN_ALPHA: u8 = 128;

/// The part of an RGBA8 picture `w` x `h` (`rgba`, rows top to bottom) a map is drawn on, its pixels at least
/// [`DRAWN_ALPHA`] opaque: `[left, top, right, bottom]` as fractions of its width and height. A small area's map
/// fills only the middle of its picture; a mod scales that part up. `None` when no pixel is, or `rgba` is not the
/// picture's size.
#[must_use]
pub fn drawn_part(w: u32, h: u32, rgba: &[u8]) -> Option<[f64; 4]> {
    let (wu, hu) = (w as usize, h as usize);
    if wu == 0 || rgba.len() != wu * hu * 4 {
        return None;
    }
    let (mut l, mut t, mut r, mut b) = (wu, hu, 0, 0);
    let opaque = |p: &[u8; 4]| p[3] >= DRAWN_ALPHA;
    for (y, row) in rgba.chunks_exact(wu * 4).enumerate() {
        let px = row.as_chunks::<4>().0;
        if let (Some(first), Some(last)) = (px.iter().position(opaque), px.iter().rposition(opaque)) {
            (l, r, t, b) = (l.min(first), r.max(last + 1), t.min(y), y + 1);
        }
    }
    (l < r).then(|| [l as f64 / wu as f64, t as f64 / hu as f64, r as f64 / wu as f64, b as f64 / hu as f64])
}

/// What one of the game's map pictures shows of the world ([`map_frame`]).
#[derive(Debug, Clone, PartialEq)]
pub struct MapFrame {
    /// The place, as the map screen names it (`LocationName`).
    pub location: String,
    /// The picture's name (`TextureName`): an area's `UI/CustomTex/Map/Field/<picture>.bntx.zs`; a dungeon's the stem
    /// of its pictures ([`dungeon_floors`]).
    pub picture: String,
    /// Its middle in the world, X (the capture's camera's), metres.
    pub x: f64,
    /// Its middle in the world, Z.
    pub z: f64,
    /// What it shows (the capture's `Height`), metres: along Z for an area's picture (its height), across X for a
    /// dungeon's (its width).
    pub depth: f64,
    /// A dungeon's (the capture's `IsDungeon`): its pictures are its floors'.
    pub dungeon: bool,
}

impl MapFrame {
    /// As `content.read.mapFrame` gives it, the picture being `w` x `h` pixels: `{"location", "picture", "left",
    /// "right", "top", "bottom", "floors"}`, the world's X at the picture's left and right edges and its Z at the
    /// picture's top and bottom edges (metres; the picture's pixels square, so an area's picture is `depth` along Z,
    /// its height, and `depth * w / h` across X, a dungeon's `depth` across X, its width, and `depth * h / w` along
    /// Z): a top-down view, the world's -Z at its top and -X at its left, as the game's map screen shows it. An area's
    /// `picture` is its own and its `floors` empty; a dungeon's `picture` is `all`, the whole dungeon's (null when it
    /// has none), and `floors` each `{"name", "back", "main", "y", "places", "rooms"}` (a picture or a height missing:
    /// null; `places` the ids as `placements` writes them). `drawn` is the part of the picture the map is drawn on
    /// ([`drawn_part`], `None`: all of it), `{"left", "top", "right", "bottom"}` as fractions of its width and height.
    /// `None` for a picture of no pixels.
    #[must_use]
    pub fn json(
        &self,
        w: u32,
        h: u32,
        drawn: Option<[f64; 4]>,
        all: Option<&str>,
        floors: &[MapFloor],
    ) -> Option<String> {
        if w == 0 || h == 0 {
            return None;
        }
        let (sx, sz) = if self.dungeon {
            // (a dungeon's capture: its Height is its picture's width, the X extent, the Z one by its ratio)
            (self.depth / 2.0, self.depth * f64::from(h) / f64::from(w) / 2.0)
        } else {
            (self.depth * f64::from(w) / f64::from(h) / 2.0, self.depth / 2.0)
        };
        let mut o = Out::new(JSON);
        let name = |o: &mut Out, s: Option<&str>| match s {
            Some(s) => o.str(s.as_bytes()),
            None => o.put("null"),
        };
        o.put("{\"location\":");
        o.str(self.location.as_bytes());
        o.put(",\"picture\":");
        name(&mut o, if self.dungeon { all } else { Some(&self.picture) });
        for (k, v) in [("left", self.x - sx), ("right", self.x + sx), ("top", self.z - sz), ("bottom", self.z + sz)] {
            o.put(&format!(",\"{k}\":"));
            put_double(&mut o, v, 9);
        }
        let [l, t, r, b] = drawn.unwrap_or([0.0, 0.0, 1.0, 1.0]);
        o.put(",\"drawn\":{");
        for (i, (k, v)) in [("left", l), ("top", t), ("right", r), ("bottom", b)].into_iter().enumerate() {
            o.put(&format!("{}\"{k}\":", if i == 0 { "" } else { "," }));
            put_double(&mut o, v, 6);
        }
        o.put("},\"floors\":[");
        for (i, f) in floors.iter().enumerate() {
            o.put(if i == 0 { "{\"name\":" } else { ",{\"name\":" });
            o.str(f.name.as_bytes());
            o.put(",\"back\":");
            name(&mut o, f.back.as_deref());
            o.put(",\"main\":");
            name(&mut o, f.main.as_deref());
            o.put(",\"y\":");
            match f.y {
                Some(y) => put_double(&mut o, y, 9),
                None => o.put("null"),
            }
            let places: Vec<String> = f.places.iter().map(|id| format!("\"{id:016x}\"")).collect();
            let rooms: Vec<String> = f.rooms.iter().map(u32::to_string).collect();
            o.put(&format!(",\"places\":[{}],\"rooms\":[{}]}}", places.join(","), rooms.join(",")));
        }
        o.put("]}");
        o.failed.is_none().then_some(o.b)
    }
}

/// The items of the array at `off`, each its type and value word; `None` when no array fits there.
fn items(x: &Doc<'_>, off: u32) -> Option<Vec<(u8, u32)>> {
    let off = off as usize;
    if !x.fits(off, 4) || x.d[off] != 0xC0 {
        return None;
    }
    let n = x.rd(off + 1, 3) as usize;
    let vals = off + 4 + ((n + 3) & !3);
    if !x.fits(off + 4, n) || !x.fits(vals, n * 4) {
        return None;
    }
    Some((0..n).map(|i| (x.d[off + 4 + i], x.rd(vals + 4 * i, 4))).collect())
}

/// The strings of the array `key` of the dictionary at `off`, in order (an item that is no string: `None`).
fn strings<'a>(x: &Doc<'a>, off: u32, key: &[u8]) -> Vec<Option<&'a [u8]>> {
    let Some((0xC0, a)) = x.dict_get(off, key) else { return Vec::new() };
    let string = |(t, v): (u8, u32)| if t == 0xA0 { x.string(v) } else { None };
    items(x, a).unwrap_or_default().into_iter().map(string).collect()
}

/// The entries of the list `key` of a map screen's file (its root a dictionary).
fn map_list<'a>(data: &'a [u8], key: &[u8]) -> Result<(Doc<'a>, Vec<(u8, u32)>), ReadError> {
    let (x, root) = Doc::open(data)?;
    let list = match x.dict_get(root, key) {
        Some((0xC0, a)) => items(&x, a).ok_or(ReadError::NoMapList)?,
        _ => return Err(ReadError::NoMapList),
    };
    Ok((x, list))
}

/// A map's place on the map screen ([`map_menu`]): what `content.read.mapParam` gives as `menu`, and the rank of its
/// capture ([`map_frame`]).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MapMenu {
    /// The place, as the map screen names it (`LocationName`).
    pub location: String,
    /// The picture's name (`TextureName`).
    pub picture: String,
    /// Its rank in the menu's list, the rank of its capture in the capture's.
    pub rank: usize,
}

/// The normal quest's map a Master Quest map stands for (`InsideTheDekuTree_MQ`: `InsideTheDekuTree`): its name
/// without its `_MQ` tail, `None` for a map without one.
#[must_use]
pub fn master_quest_base(map: &str) -> Option<&str> {
    map.strip_suffix("_MQ").filter(|base| !base.is_empty())
}

/// `map`'s place on the map screen, from its menu file's bytes ([`MAP_MENU_FILE`]'s): the place whose `BancName`
/// names the map and whose `LocationName` is the map itself, with a picture of the same rank, else the first place
/// that names it (an `_Alternative` its `ChangeBancInfo` lists: the map it stands for, its name without
/// `_Alternative`), and the `TextureName` of the same rank. A Master Quest map that no place names
/// ([`master_quest_base`]) has its normal quest's map's place: the same rooms, drawn by the same pictures. `None`
/// when no place names the map or its picture's name is empty.
pub fn map_menu(menu: &[u8], map: &str) -> Result<Option<MapMenu>, ReadError> {
    match map_menu_named(menu, map)? {
        None => master_quest_base(map).map_or(Ok(None), |base| map_menu_named(menu, base)),
        found => Ok(found),
    }
}

/// [`map_menu`] of the place that names `map` itself.
fn map_menu_named(menu: &[u8], map: &str) -> Result<Option<MapMenu>, ReadError> {
    let (m, places) = map_list(menu, b"MapMenuParamArray")?;
    let named = |s: Option<&[u8]>| s == Some(map.as_bytes());
    let mut found = None;
    for (rank, &(t, place)) in places.iter().enumerate() {
        if t != 0xC1 {
            continue;
        }
        let maps = strings(&m, place, b"BancName");
        let at = maps.iter().position(|b| named(*b)).or_else(|| {
            // (an alternative map of the place's: its base map's picture)
            let Some((0xC0, alts)) = m.dict_get(place, b"ChangeBancInfo") else { return None };
            let listed = items(&m, alts)
                .unwrap_or_default()
                .into_iter()
                .any(|(t, d)| t == 0xC1 && matches!(m.dict_get(d, b"BancName"), Some((0xA0, s)) if named(m.string(s))));
            let base = map.strip_suffix("_Alternative").filter(|_| listed)?;
            maps.iter().position(|b| *b == Some(base.as_bytes()))
        });
        if let Some(at) = at {
            // (the place named as the map wins over an earlier one that lists it, as HyruleCastle's lists
            // GanonCastle, when its picture is there; with none named so, or named with no picture, the first
            // that lists it)
            let own = matches!(m.dict_get(place, b"LocationName"), Some((0xA0, s)) if named(m.string(s)));
            let pictured = matches!(strings(&m, place, b"TextureName").get(at), Some(Some(p)) if !p.is_empty());
            if found.is_none() || (own && pictured) {
                found = Some((rank, place, at));
            }
            if own && pictured {
                break;
            }
        }
    }
    let Some((rank, place, at)) = found else { return Ok(None) };
    let picture = match strings(&m, place, b"TextureName").get(at) {
        Some(Some(p)) if !p.is_empty() => *p,
        _ => return Ok(None),
    };
    let location = match m.dict_get(place, b"LocationName") {
        Some((0xA0, s)) => m.string(s).unwrap_or_default(),
        _ => b"",
    };
    Ok(Some(MapMenu {
        location: String::from_utf8_lossy(location).into_owned(),
        picture: String::from_utf8_lossy(picture).into_owned(),
        rank,
    }))
}

/// What `map`'s picture on the map screen shows of the world, from the map screen's files' bytes (`menu`
/// [`MAP_MENU_FILE`]'s, `capture` [`MAP_CAPTURE_FILE`]'s): its place ([`map_menu`]) and the capture of the place's
/// rank in the capture's list (its `CameraPos`'s X and Z, its `Height`, `IsDungeon`: a dungeon's, whose `TextureName`
/// is the stem of its floors' pictures). `None` when no place names the map, its picture's name is empty, or its
/// capture is missing or has no camera or no height.
pub fn map_frame(menu: &[u8], capture: &[u8], map: &str) -> Result<Option<MapFrame>, ReadError> {
    let Some(place) = map_menu(menu, map)? else { return Ok(None) };
    let (c, captures) = map_list(capture, b"MapCaptureParamArray")?;
    let Some(&(0xC1, cap)) = captures.get(place.rank) else { return Ok(None) };
    let dungeon = matches!(c.dict_get(cap, b"IsDungeon"), Some((0xD0, v)) if v != 0);
    let num = |d: u32, key: &[u8]| c.dict_get(d, key).and_then(|(t, v)| number(&c, t, v));
    let camera = match c.dict_get(cap, b"CameraPos") {
        Some((0xC1, d)) => d,
        _ => return Ok(None),
    };
    let (Some(x), Some(z), Some(depth)) = (num(camera, b"X"), num(camera, b"Z"), num(cap, b"Height")) else {
        return Ok(None);
    };
    if depth <= 0.0 {
        return Ok(None);
    }
    Ok(Some(MapFrame { location: place.location, picture: place.picture, x, z, depth, dungeon }))
}

// ---- a page of the maps file

/// How a key of a map page is written ([`map_param`]); a value of another type is left out, as a key the page lacks.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Kind {
    /// A 64-bit id or hash (an int or a uint of any width): 16 lower-case hex digits, as `placements` writes an id.
    Hex,
    /// A 32-bit int or uint, as a number.
    Int,
    /// A number (an int, a uint, a float or a double): a float's 9 significant digits, any other's 17, so a value
    /// written back is the one read.
    Num,
    Bool,
    Str,
    /// An array of three numbers, `[x, y, z]`.
    Vec3,
    /// An array of 32-bit ints.
    Ints,
}

/// A chest (`TBox`): its placement and where it is.
const TBOX: &[(&str, Kind)] = &[("InstanceID", Kind::Hex), ("Trans", Kind::Vec3)];
/// A place the map screen shows an icon of (`Facility`: a shop, a Great Fairy, a Heart Piece...).
const FACILITY: &[(&str, Kind)] = &[
    ("InstanceID", Kind::Hex),
    ("IconType", Kind::Int),
    ("GameDataHashName", Kind::Str),
    ("Trans", Kind::Vec3),
    ("HeartPieceHash0", Kind::Hex),
    ("HeartPieceHash1", Kind::Hex),
];
/// A Gold Skulltula (`CollectSign`).
const COLLECT_SIGN: &[(&str, Kind)] = &[
    ("InstanceID", Kind::Hex),
    ("Trans", Kind::Vec3),
    ("OriginTrans", Kind::Vec3),
    ("IsUseOriginTrans", Kind::Bool),
    ("IsInBox", Kind::Bool),
];
/// A Piece of Heart (`CollectHeart`).
const COLLECT_HEART: &[(&str, Kind)] = &[
    ("InstanceID", Kind::Hex),
    ("ActorHash", Kind::Hex),
    ("GameDataHashName", Kind::Str),
    ("Trans", Kind::Vec3),
    ("Type", Kind::Int),
    ("IsInvisible", Kind::Bool),
];
/// An entrance the map screen shows an icon of (`EntranceAnchor`, a `MapIconEntranceAnchor`): the icon, which way it
/// turns, the place it leads to and whether it shows.
const ENTRANCE_ANCHOR: &[(&str, Kind)] = &[
    ("InstanceID", Kind::Hex),
    ("IconType", Kind::Int),
    ("IconRotate", Kind::Int),
    ("Location", Kind::Str),
    ("Trans", Kind::Vec3),
    ("IsVisible", Kind::Bool),
];
/// Where the map shows Link after a warp (`PlayerIconAnchor`, a `PlayerIconMapWarpPosAnchor`), and which way he faces.
const PLAYER_ICON_ANCHOR: &[(&str, Kind)] = &[("InstanceID", Kind::Hex), ("Trans", Kind::Vec3), ("Rotate", Kind::Vec3)];
/// An area of a page (a page's `CenterTrans`): its id, its room, its middle and its minimap's scale.
const PAGE_AREA: &[(&str, Kind)] =
    &[("AreaID", Kind::Int), ("RoomNo", Kind::Int), ("Trans", Kind::Vec3), ("ZoomScale", Kind::Num)];
/// A dungeon's door or shutter (`Door`): where it is, which way it turns, whether it opens on the boss's room and its
/// chains.
const DOOR: &[(&str, Kind)] = &[
    ("InstanceID", Kind::Hex),
    ("Trans", Kind::Vec3),
    ("Rotate", Kind::Vec3),
    ("IsBossRoom", Kind::Bool),
    ("IsChainLocked", Kind::Bool),
    ("ChainLockHash", Kind::Hex),
];
/// A tablet that changes the water's level (`StoneTablet`), to which level.
const STONE_TABLET: &[(&str, Kind)] =
    &[("InstanceID", Kind::Hex), ("Trans", Kind::Vec3), ("WaterLevelChange", Kind::Int)];
/// A room of a dungeon (`Room`), by its index: the floors it is on, its middle and its minimap's scale.
const ROOM: &[(&str, Kind)] =
    &[("Floor", Kind::Ints), ("CenterTrans", Kind::Vec3), ("ZoomScale", Kind::Num), ("IsInvisibleMiniMap", Kind::Bool)];
/// A way into a room (a room's `Entrance`, a `DungeonRoomArea`): its placement and where it is.
const ROOM_ENTRANCE: &[(&str, Kind)] = &[("InstanceID", Kind::Hex), ("Trans", Kind::Vec3)];
/// An area of a room (`AreaAnchor`): its id, its middle and its minimap's scale.
const ROOM_AREA: &[(&str, Kind)] = &[("AreaID", Kind::Int), ("Trans", Kind::Vec3), ("ZoomScale", Kind::Num)];
/// A room's lists.
const ROOM_LISTS: &[(&str, &[(&str, Kind)])] = &[("Entrance", ROOM_ENTRANCE), ("AreaAnchor", ROOM_AREA)];
/// A page's own values.
const PAGE_VALUES: &[(&str, Kind)] =
    &[("MapMode", Kind::Int), ("MinFloor", Kind::Int), ("FloorNum", Kind::Int), ("BossRoomId", Kind::Int)];
/// A page's lists of its whole (an area's, or a dungeon's over all its floors).
const PAGE_LISTS: &[(&str, &[(&str, Kind)])] = &[
    ("Facility", FACILITY),
    ("CollectSign", COLLECT_SIGN),
    ("CollectSignAll", COLLECT_SIGN),
    ("CollectHeart", COLLECT_HEART),
    ("CollectHeartAll", COLLECT_HEART),
    ("TBox", TBOX),
    ("EntranceAnchor", ENTRANCE_ANCHOR),
    ("PlayerIconAnchor", PLAYER_ICON_ANCHOR),
    ("CenterTrans", PAGE_AREA),
];
/// A floor's lists.
const FLOOR_LISTS: &[(&str, &[(&str, Kind)])] = &[
    ("Facility", FACILITY),
    ("CollectSign", COLLECT_SIGN),
    ("CollectHeart", COLLECT_HEART),
    ("TBox", TBOX),
    ("Door", DOOR),
    ("EntranceAnchor", ENTRANCE_ANCHOR),
    ("PlayerIconAnchor", PLAYER_ICON_ANCHOR),
    ("StoneTablet", STONE_TABLET),
];

/// The array at `off` without reading its items: where its types and its values start, and how many; `None` when no
/// array fits there.
#[derive(Clone, Copy)]
struct Items {
    types: usize,
    vals: usize,
    n: usize,
}

impl Items {
    fn at(x: &Doc<'_>, off: u32) -> Option<Items> {
        let off = off as usize;
        if !x.fits(off, 4) || x.d[off] != 0xC0 {
            return None;
        }
        let n = x.rd(off + 1, 3) as usize;
        let vals = off + 4 + ((n + 3) & !3);
        (x.fits(off + 4, n) && x.fits(vals, n * 4)).then_some(Items { types: off + 4, vals, n })
    }
    /// Item `i`'s type and value word (`i` below `n`).
    fn get(self, x: &Doc<'_>, i: usize) -> (u8, u32) {
        (x.d[self.types + i], x.rd(self.vals + 4 * i, 4))
    }
}

/// Whether a dictionary, its header and its entries, fits at `off`.
fn dict_fits(x: &Doc<'_>, off: u32) -> bool {
    let off = off as usize;
    x.fits(off, 4) && x.d[off] == 0xC1 && x.fits(off + 4, x.rd(off + 1, 3) as usize * 8)
}

/// The most work one map page's read does, in steps: first a byte of the key table each, its keys' ends looked for
/// once ([`Doc::keys_end`]); then an entry of a dictionary looked at one and its key's compare as many as the key
/// asked for has bytes, an item of a list or an array one. A page's lists may point at one entry many times, so the
/// JSON's cap alone does not bound the work; the game's largest page takes some tens of thousands.
pub const MAP_STEPS: usize = 1 << 22;

/// `n` more steps; `false` (and `o` stopped) past [`MAP_STEPS`].
fn spend(o: &mut Out, n: usize) -> bool {
    o.steps = o.steps.saturating_add(n);
    if o.steps <= MAP_STEPS {
        return true;
    }
    o.overrun = true;
    o.failed.get_or_insert(Fail::TooLarge);
    false
}

/// Whether the dictionary entry at `e` has the key `key`, its compare spent from `steps` (one and `key`'s length):
/// [`Fail::Broken`] when its key is not in the key table, [`Fail::TooLarge`] past [`MAP_STEPS`].
fn entry_is(x: &Doc<'_>, e: usize, key: &[u8], steps: &mut usize) -> Result<bool, Fail> {
    *steps = steps.saturating_add(1 + key.len());
    if *steps > MAP_STEPS {
        return Err(Fail::TooLarge);
    }
    x.key_is(x.rd(e, 3), key).ok_or(Fail::Broken)
}

/// The value of `key` in the dictionary at `off` (one that fits, [`dict_fits`]), each entry's compare spent
/// ([`entry_is`]); an entry whose key is not in the key table is broken, and a compare past [`MAP_STEPS`] an overrun
/// (either way `o` stopped, `None`).
fn find(x: &Doc<'_>, o: &mut Out, off: u32, key: &[u8]) -> Option<(u8, u32)> {
    let off = off as usize;
    for i in 0..x.rd(off + 1, 3) as usize {
        if o.failed.is_some() {
            return None;
        }
        let e = off + 4 + 8 * i;
        match entry_is(x, e, key, &mut o.steps) {
            Ok(true) => return Some((x.d[e + 3], x.rd(e + 4, 4))),
            Ok(false) => {}
            Err(Fail::TooLarge) => {
                o.overrun = true;
                o.failed.get_or_insert(Fail::TooLarge);
            }
            Err(Fail::Broken) => o.fail(),
        }
    }
    None
}

/// Whether the value of type `t` and word `v` is a `kind` ([`put_field`] writes it, `false`: left out), without
/// making anything: [`Fail::Broken`] when it, or an item of an array it is, points outside the file. An array's items
/// are looked at a step each ([`spend`]) until one is of another type (the array left out), [`Fail::TooLarge`] past
/// [`MAP_STEPS`]; one whose items are all the kind's but cannot fit in what is left of `o` (each at least a digit and
/// a comma) is [`Fail::TooLarge`] too. A string's place is checked here, its end by [`put_field`] (looked for no
/// further than the JSON has room for: a string with no end there is too large to write).
fn field_is(x: &Doc<'_>, o: &mut Out, (t, v): (u8, u32), kind: Kind) -> Result<bool, Fail> {
    let fits = |(t, v): (u8, u32)| !matches!(t, 0xD4..=0xD6) || x.fits(v as usize, 8);
    if !fits((t, v)) {
        return Err(Fail::Broken);
    }
    let int = |t: u8| matches!(t, 0xD1 | 0xD3);
    Ok(match kind {
        Kind::Hex => matches!(t, 0xD1 | 0xD3 | 0xD4 | 0xD5),
        Kind::Int => int(t),
        Kind::Num => number(x, t, v).is_some(),
        Kind::Bool => t == 0xD0,
        Kind::Str if t == 0xA0 => x.string_raw(v).map(|_| true).ok_or(Fail::Broken)?,
        Kind::Str => false,
        Kind::Vec3 | Kind::Ints if t == 0xC0 => {
            let a = Items::at(x, v).ok_or(Fail::Broken)?;
            if kind == Kind::Vec3 && a.n != 3 {
                return Ok(false);
            }
            for i in 0..a.n {
                if !spend(o, 1) {
                    return Err(Fail::TooLarge);
                }
                let (t, v) = a.get(x, i);
                if !fits((t, v)) {
                    return Err(Fail::Broken);
                }
                if !(if kind == Kind::Vec3 { number(x, t, v).is_some() } else { int(t) }) {
                    return Ok(false);
                }
            }
            if a.n.saturating_mul(2).saturating_add(1) > o.limit.saturating_sub(o.b.len()) {
                return Err(Fail::TooLarge);
            }
            true
        }
        Kind::Vec3 | Kind::Ints => false,
    })
}

/// A number of type `t` and word `v` (it is one): a float's 9 significant digits, any other's 17.
fn put_number(x: &Doc<'_>, o: &mut Out, (t, v): (u8, u32)) {
    match number(x, t, v) {
        Some(d) => o.put(&fmt_g(d, if t == 0xD2 { 9 } else { 17 })),
        None => o.put("null"),
    }
}

/// The value of type `t` and word `v`, a `kind` ([`field_is`] said so), into `o` an item at a time, so it stops at
/// `o`'s limit before making more.
fn put_field(x: &Doc<'_>, o: &mut Out, (t, v): (u8, u32), kind: Kind) {
    match kind {
        Kind::Hex => {
            let q = if matches!(t, 0xD4 | 0xD5) { x.rd64(v as usize) } else { u64::from(v) };
            o.put(&format!("\"{q:016x}\""));
        }
        Kind::Int => o.put(&if t == 0xD1 { (v as i32).to_string() } else { v.to_string() }),
        Kind::Num => put_number(x, o, (t, v)),
        Kind::Bool => o.put(if v != 0 { "true" } else { "false" }),
        Kind::Str => {
            let Some((at, span)) = x.string_raw(v) else { return o.fail() };
            // (its end looked for no further than the JSON has room for)
            let room = o.limit.saturating_sub(o.b.len());
            match x.d[at..at + span.min(room)].iter().position(|&c| c == 0) {
                Some(n) => o.str(&x.d[at..at + n]),
                None if span > room => {
                    o.failed.get_or_insert(Fail::TooLarge);
                }
                None => o.fail(),
            }
        }
        Kind::Vec3 | Kind::Ints => {
            let Some(a) = Items::at(x, v) else { return o.fail() };
            o.put("[");
            for i in 0..a.n {
                if o.failed.is_some() {
                    return;
                }
                o.put(if i > 0 { "," } else { "" });
                let (t, v) = a.get(x, i);
                match kind {
                    Kind::Vec3 => put_number(x, o, (t, v)),
                    _ => o.put(&if t == 0xD1 { (v as i32).to_string() } else { v.to_string() }),
                }
            }
            o.put("]");
        }
    }
}

/// The keys of `fields` the dictionary at `off` (one that fits) has, each `,"<key>":<value>` (`first`: the first
/// without its comma), in their order (a key it lacks, or one of another type, left out); whether it put none and
/// `first` was set.
fn put_fields(x: &Doc<'_>, o: &mut Out, off: u32, fields: &[(&str, Kind)], mut first: bool) -> bool {
    for &(k, kind) in fields {
        let Some(tv) = find(x, o, off, k.as_bytes()) else { continue };
        match field_is(x, o, tv, kind) {
            Ok(true) => {}
            Ok(false) => continue,
            Err(f) => {
                o.failed.get_or_insert(f);
                return first;
            }
        }
        o.put(if first { "\"" } else { ",\"" });
        o.put(k);
        o.put("\":");
        put_field(x, o, tv, kind);
        first = false;
    }
    first
}

/// The dictionary at `off` as an object of the keys of `fields` it has ([`put_fields`]), then its lists `lists`
/// ([`put_lists`]); a dictionary that does not fit there is broken.
fn put_entry(x: &Doc<'_>, o: &mut Out, off: u32, fields: &[(&str, Kind)], lists: &[(&str, &[(&str, Kind)])]) {
    if !dict_fits(x, off) {
        return o.fail();
    }
    o.put("{");
    let first = put_fields(x, o, off, fields, true);
    put_lists(x, o, off, lists, first);
    o.put("}");
}

/// The list `key` of the dictionary at `off` (one that fits), an item at a time (each spent, [`spend`]):
/// `,"<key>":[` (`first`: without its comma) then each item by `each` (an item that is no dictionary `null`, so an
/// item's index is the file's), then `]`. A list the dictionary lacks, or one that is no array, is left out; one that
/// does not fit is broken. Whether it put nothing and `first` was set.
fn put_list(
    x: &Doc<'_>,
    o: &mut Out,
    off: u32,
    key: &str,
    first: bool,
    each: &mut dyn FnMut(&mut Out, usize, u32),
) -> bool {
    let Some((0xC0, a)) = find(x, o, off, key.as_bytes()) else { return first };
    let Some(a) = Items::at(x, a) else {
        o.fail();
        return first;
    };
    o.put(&format!("{}\"{key}\":[", if first { "" } else { "," }));
    for i in 0..a.n {
        if o.failed.is_some() || !spend(o, 1) {
            return false;
        }
        o.put(if i > 0 { "," } else { "" });
        match a.get(x, i) {
            (0xC1, item) => each(o, i, item),
            _ => o.put("null"),
        }
    }
    o.put("]");
    false
}

/// The lists `lists` of the dictionary at `off` ([`put_list`]; `first`: the first without its comma), each item an
/// object of its fields.
fn put_lists(x: &Doc<'_>, o: &mut Out, off: u32, lists: &[(&str, &[(&str, Kind)])], mut first: bool) {
    for &(k, fields) in lists {
        first = put_list(x, o, off, k, first, &mut |o, _, item| put_entry(x, o, item, fields, &[]));
    }
}

/// Which dungeon a map is of, from its DungeonParam ([`map_dungeon`]).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MapDungeon {
    /// The DungeonParam's name (`Scene/Component/DungeonParam/<param>.game__scene__DungeonParam.bgyml`).
    pub param: String,
    /// The dungeon its `TargetGameData` names, whose `DungeonInfo.<name>` flags hold its map, compass and boss key:
    /// the param's name, or that name without `_Child` or `_Adult`, the one whose hash it is. `None` when it names
    /// none, or a dungeon by another name (only those two names are tried).
    pub name: Option<String>,
    /// An area's, not a dungeon's (its `IsFieldData`).
    pub field: bool,
}

/// What a page is beside its maps file's entry ([`map_param`]): the map screen's place of it ([`map_menu`]), its
/// capture ([`map_frame`]) and its dungeon ([`map_dungeon`]).
#[derive(Debug, Clone, Copy)]
pub struct MapPage<'a> {
    /// The map screen's place of it, `None` when the map screen names none.
    pub menu: Option<&'a MapMenu>,
    /// The capture its picture was made by, `None` when there is none.
    pub frame: Option<&'a MapFrame>,
    /// The dungeon its map is of, `None` when its map's parameters name no DungeonParam.
    pub dungeon: Option<&'a MapDungeon>,
}

/// The maps file `data`, its page `page`'s dictionary (`None`: it has no such page, or that page is no dictionary)
/// and the steps its lookup spent ([`entry_is`]). A root that is no dictionary, or does not fit, is
/// [`ReadError::NoMapPages`]; a page that does not fit, a key table with a key that does not end ([`Doc::keys_end`],
/// its bytes the first steps spent) or a root entry whose key is not in the key table, [`ReadError::DocBroken`]; a
/// lookup past [`MAP_STEPS`], the key table's ends looked for with it (a key that runs past them, ended or not),
/// [`ReadError::MapPageTooLong`].
fn map_page<'a>(data: &'a [u8], page: &str) -> Result<(Doc<'a>, Option<u32>, usize), ReadError> {
    let (x, root) = Doc::open(data)?;
    if !dict_fits(&x, root) {
        return Err(ReadError::NoMapPages);
    }
    // (every key ends, so a compare that stops at the key asked for is exact: [`Doc::key_is`])
    let mut steps = match x.keys_end(MAP_STEPS) {
        Ok(looked) => looked,
        Err(Fail::TooLarge) => return Err(ReadError::MapPageTooLong),
        Err(Fail::Broken) => return Err(ReadError::DocBroken),
    };
    for i in 0..x.rd(root as usize + 1, 3) as usize {
        let e = root as usize + 4 + 8 * i;
        match entry_is(&x, e, page.as_bytes(), &mut steps) {
            Ok(true) => {}
            Ok(false) => continue,
            Err(Fail::TooLarge) => return Err(ReadError::MapPageTooLong),
            Err(Fail::Broken) => return Err(ReadError::DocBroken),
        }
        return match (x.d[e + 3], x.rd(e + 4, 4)) {
            (0xC1, p) if dict_fits(&x, p) => Ok((x, Some(p), steps)),
            (0xC1, _) => Err(ReadError::DocBroken),
            _ => Ok((x, None, steps)),
        };
    }
    Ok((x, None, steps))
}

/// Whether the maps file `data` has the page `page` ([`map_param`] gives it); before reading what else it needs.
pub fn has_map_page(data: &[u8], page: &str) -> Result<bool, ReadError> {
    map_page(data, page).map(|(_, p, _)| p.is_some())
}

/// A page of the normal quest's maps file ([`MAP_PARAM_FILE`]), as [`map_param_in`] gives it.
pub fn map_param(data: &[u8], page: &str, at: &MapPage<'_>) -> Result<Option<String>, ReadError> {
    map_param_in(data, MAP_PARAM_FILE, page, at)
}

/// One page of a maps file (`data`, the file `file` names: [`MAP_PARAM_FILE`] or Master Quest's
/// [`MAP_PARAM_MQ_FILE`]; its root a dictionary by page, the map's name), as `content.read.mapParam` gives it:
/// `{"page", "file"}` (`file` the maps file, a typed patch's target), then the
/// page's own values ([`PAGE_VALUES`]) and lists ([`PAGE_LISTS`]), its `Floor`s (each with `name`, the floor as the
/// map screen names it, null past `B9` to `9F`; its `TransY` and its lists, [`FLOOR_LISTS`]) and its `Room`s (each
/// its values, [`ROOM`], then its lists, [`ROOM_LISTS`]), by the file's own keys so a path here is a typed patch's
/// path; then `menu` (`{"location", "picture"}`), `capture` (`{"x", "z", "height", "dungeon"}`) and `dungeon`
/// (`{"param", "name", "field"}`), each null when `at` has none. A key the page lacks, or of another type, is left
/// out; an item of a list that is no dictionary is null. `None` when the file has no such page;
/// [`ReadError::DocTooLarge`] past [`JSON`] bytes (made a value at a time, so no more than that is made),
/// [`ReadError::MapPageTooLong`] past [`MAP_STEPS`] (the root's lookup with it), [`ReadError::DocBroken`] when a
/// list, an entry, a value or a key it reads points outside the file, and [`ReadError::NoMapPages`] when the root
/// is no dictionary.
pub fn map_param_in(data: &[u8], file: &str, page: &str, at: &MapPage<'_>) -> Result<Option<String>, ReadError> {
    let (x, p, steps) = match map_page(data, page)? {
        (x, Some(p), steps) => (x, p, steps),
        (_, None, _) => return Ok(None),
    };
    let mut o = Out::new(JSON);
    // (the root's lookup spent its share)
    o.steps = steps;
    o.put("{\"page\":");
    o.str(page.as_bytes());
    o.put(",\"file\":");
    o.str(file.as_bytes());
    put_fields(&x, &mut o, p, PAGE_VALUES, false);
    put_lists(&x, &mut o, p, PAGE_LISTS, false);
    let lowest = find(&x, &mut o, p, b"MinFloor").and_then(|(t, v)| number(&x, t, v)).unwrap_or(0.0) as i64;
    put_list(&x, &mut o, p, "Floor", false, &mut |o, i, f| {
        if !dict_fits(&x, f) {
            return o.fail();
        }
        o.put("{\"name\":");
        match floor_name(lowest.saturating_add(i as i64)) {
            Some(n) => o.str(n.as_bytes()),
            None => o.put("null"),
        }
        put_fields(&x, o, f, &[("TransY", Kind::Num)], false);
        put_lists(&x, o, f, FLOOR_LISTS, false);
        o.put("}");
    });
    put_list(&x, &mut o, p, "Room", false, &mut |o, _, r| put_entry(&x, o, r, ROOM, ROOM_LISTS));
    o.put(",\"menu\":");
    put_menu(&mut o, at.menu);
    o.put(",\"capture\":");
    put_capture(&mut o, at.frame);
    match at.dungeon {
        Some(d) => {
            o.put(",\"dungeon\":{\"param\":");
            o.str(d.param.as_bytes());
            o.put(",\"name\":");
            match &d.name {
                Some(n) => o.str(n.as_bytes()),
                None => o.put("null"),
            }
            o.put(if d.field { ",\"field\":true}" } else { ",\"field\":false}" });
        }
        None => o.put(",\"dungeon\":null"),
    }
    o.put("}");
    match o.failed {
        None => Ok(Some(o.b)),
        Some(Fail::TooLarge) if o.overrun => Err(ReadError::MapPageTooLong),
        Some(Fail::TooLarge) => Err(ReadError::DocTooLarge { limited: false }),
        Some(Fail::Broken) => Err(ReadError::DocBroken),
    }
}

/// A page's place on the map screen as `menu` ([`map_param_in`], [`map_pages_json`]): `{"location", "picture"}`,
/// null for none.
fn put_menu(o: &mut Out, menu: Option<&MapMenu>) {
    let Some(m) = menu else { return o.put("null") };
    o.put("{\"location\":");
    o.str(m.location.as_bytes());
    o.put(",\"picture\":");
    o.str(m.picture.as_bytes());
    o.put("}");
}

/// A page's capture as `capture` ([`map_param_in`], [`map_pages_json`]): `{"x", "z", "height", "dungeon"}`, null for
/// none.
fn put_capture(o: &mut Out, frame: Option<&MapFrame>) {
    let Some(f) = frame else { return o.put("null") };
    o.put("{");
    for (i, (k, v)) in [("x", f.x), ("z", f.z), ("height", f.depth)].into_iter().enumerate() {
        o.put(&format!("{}\"{k}\":", if i == 0 { "" } else { "," }));
        // (17 digits: a double's whole, and a float's read back as itself)
        put_double(o, v, 17);
    }
    o.put(if f.dungeon { ",\"dungeon\":true}" } else { ",\"dungeon\":false}" });
}

/// The longest page name `content.read.mapParam` takes, in bytes.
const PAGE_NAME: usize = 63;

/// The pages of a maps file (`data`, [`MAP_PARAM_FILE`]'s or [`MAP_PARAM_MQ_FILE`]'s), in the file's order: each key
/// of its root whose value is a dictionary (a page [`map_param_in`] gives) and that `content.read.mapParam` takes as a
/// page's name (1 to 63 letters, digits and `_`; another key is left out, as no page that can be asked for). Each
/// key's bytes are looked at no further than such a name's end, so a file of long keys is read in time linear in
/// its root. A root that is no dictionary, or does not fit, is [`ReadError::NoMapPages`]; a root entry whose key is
/// not in the key table, or a page that does not fit, [`ReadError::DocBroken`].
pub fn map_page_names(data: &[u8]) -> Result<Vec<String>, ReadError> {
    let (x, root) = Doc::open(data)?;
    if !dict_fits(&x, root) {
        return Err(ReadError::NoMapPages);
    }
    let mut pages = Vec::new();
    for i in 0..x.rd(root as usize + 1, 3) as usize {
        let e = root as usize + 4 + 8 * i;
        let (at, span) = x.table_raw(x.h.keys, x.h.nkeys, x.rd(e, 3)).ok_or(ReadError::DocBroken)?;
        match (x.d[e + 3], x.rd(e + 4, 4)) {
            (0xC1, p) if dict_fits(&x, p) => {}
            (0xC1, _) => return Err(ReadError::DocBroken),
            _ => continue,
        }
        // (a name and its NUL, at most: a longer key, or one with no end there, is no page's name)
        let head = &x.d[at..at + span.min(PAGE_NAME + 1)];
        let Some(n) = head.iter().position(|&c| c == 0) else { continue };
        let name = &head[..n];
        if !name.is_empty() && name.iter().all(|c| c.is_ascii_alphanumeric() || *c == b'_') {
            pages.push(String::from_utf8_lossy(name).into_owned());
        }
    }
    Ok(pages)
}

/// A page as `content.read.mapPages` lists it ([`map_pages_json`]).
#[derive(Debug, Clone, Copy)]
pub struct MapPageEntry<'a> {
    /// The page, a map's name.
    pub page: &'a str,
    /// The maps file it is read from (one of [`MAP_PARAM_FILES`]).
    pub file: &'a str,
    /// Its place on the map screen ([`map_menu`]), `None` when the map screen names none.
    pub menu: Option<&'a MapMenu>,
    /// The capture its picture was made by ([`map_frame`]), `None` when there is none.
    pub frame: Option<&'a MapFrame>,
}

/// What `content.read.mapPages` answers: `[{"page", "file", "menu", "capture"}]` in the order given, `menu` and
/// `capture` as [`map_param_in`] writes them (null for none). [`ReadError::DocTooLarge`] past [`JSON`] bytes.
pub fn map_pages_json(pages: &[MapPageEntry<'_>]) -> Result<String, ReadError> {
    let mut o = Out::new(JSON);
    o.put("[");
    for (i, p) in pages.iter().enumerate() {
        o.put(if i == 0 { "{\"page\":" } else { ",{\"page\":" });
        o.str(p.page.as_bytes());
        o.put(",\"file\":");
        o.str(p.file.as_bytes());
        o.put(",\"menu\":");
        put_menu(&mut o, p.menu);
        o.put(",\"capture\":");
        put_capture(&mut o, p.frame);
        o.put("}");
    }
    o.put("]");
    match o.failed {
        None => Ok(o.b),
        Some(_) => Err(ReadError::DocTooLarge { limited: false }),
    }
}

/// A map's game parameters (not compressed): `DungeonParam` the file of its dungeon's, `$parent` the map whose
/// parameters it inherits (a map's adult's of its child's).
#[must_use]
pub fn game_banc_param_file(map: &str) -> String {
    format!("Banc/GameBancParam/{map}.game__banc__GameBancParam.bgyml")
}

/// A DungeonParam's file (not compressed): `TargetGameData` the hash of its dungeon's name, `IsFieldData` an area's.
#[must_use]
pub fn dungeon_param_file(name: &str) -> String {
    format!("Scene/Component/DungeonParam/{name}.game__scene__DungeonParam.bgyml")
}

/// The name in a parameter file's reference (`Work/<dir>/<name>.<kind>.gyml`): `<name>` when `<dir>` is `dir` and
/// the name is 1 to 63 letters, digits and `_`.
fn reference_name<'a>(r: &'a [u8], dir: &str) -> Option<&'a str> {
    let r = std::str::from_utf8(r).ok()?;
    let rest = r.strip_prefix("Work/")?.strip_prefix(dir)?.strip_prefix('/')?;
    let (name, _) = rest.split_once('.')?;
    ((1..=63).contains(&name.len()) && name.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_')).then_some(name)
}

/// What a map's game parameters (`data`, [`game_banc_param_file`]'s) name: its DungeonParam's name and the map whose
/// parameters it inherits (`$parent`), each `None` when it names none.
pub fn game_banc_links(data: &[u8]) -> Result<(Option<String>, Option<String>), ReadError> {
    let (x, root) = Doc::open(data)?;
    let named = |key: &[u8], dir: &str| match x.dict_get(root, key) {
        Some((0xA0, s)) => x.string(s).and_then(|r| reference_name(r, dir)).map(str::to_owned),
        _ => None,
    };
    Ok((named(b"DungeonParam", "Scene/Component/DungeonParam"), named(b"$parent", "Banc/GameBancParam")))
}

/// Which dungeon the DungeonParam `param` (`data`, [`dungeon_param_file`]'s) is of.
pub fn map_dungeon(data: &[u8], param: &str) -> Result<MapDungeon, ReadError> {
    let (x, root) = Doc::open(data)?;
    let field = matches!(x.dict_get(root, b"IsFieldData"), Some((0xD0, v)) if v != 0);
    let target = match x.dict_get(root, b"TargetGameData") {
        Some((0xD1 | 0xD3, v)) => Some(v),
        _ => None,
    };
    let stem = ["_Child", "_Adult"].iter().find_map(|t| param.strip_suffix(t).filter(|s| !s.is_empty()));
    let name = target
        .and_then(|h| [Some(param), stem].into_iter().flatten().find(|n| crate::patch::flag_hash(n.as_bytes()) == h));
    Ok(MapDungeon { param: param.to_owned(), name: name.map(str::to_owned), field })
}

// ---- texts

/// A text archive read for lookups: its bytes, and the message files read from it so far (at most [`TEXT_FILES`]).
#[derive(Debug, Clone)]
pub struct Texts {
    sarc: Vec<u8>,
    kept: Vec<(String, Msbt)>,
    next: usize,
}

impl Texts {
    /// A text archive over its bytes (decompressed), [`ReadError::NotSarc`] when it is not a SARC.
    pub fn new(sarc: Vec<u8>) -> Result<Texts, ReadError> {
        if sarc.len() < 0x14 || !sarc.starts_with(b"SARC") {
            return Err(ReadError::NotSarc);
        }
        Ok(Texts { sarc, kept: Vec::new(), next: 0 })
    }

    /// The text of `label` in the message file `file`: as plain UTF-8 ([`plain`]), or `with_tags` as a text with
    /// control tags (the game's named tags by their names). `None` when the archive has no such file or the file no
    /// such label.
    pub fn text(&mut self, file: &str, label: &str, with_tags: bool) -> Result<Option<String>, ReadError> {
        let at = match self.kept.iter().position(|(name, _)| name == file) {
            Some(at) => at,
            None => {
                let members = crate::sarc::members(&self.sarc).map_err(|_| ReadError::ArchiveBroken)?;
                let Some(m) = members.iter().find(|m| m.name == file.as_bytes()) else { return Ok(None) };
                let msbt = Msbt::read(m.data)?;
                if self.kept.len() < TEXT_FILES {
                    self.kept.push((file.to_owned(), msbt));
                    self.kept.len() - 1
                } else {
                    // (the oldest let go: read again when asked)
                    let at = self.next % TEXT_FILES;
                    self.next += 1;
                    self.kept[at] = (file.to_owned(), msbt);
                    at
                }
            }
        };
        let m = &self.kept[at].1;
        let Some(e) = m.get(label.as_bytes()) else { return Ok(None) };
        Ok(Some(if with_tags {
            tags::tagged_text(&e.text, m.encoding, Tags::game())
        } else {
            plain(&e.text, m.encoding)
        }))
    }

    /// The bytes it holds (its archive).
    #[must_use]
    pub fn bytes(&self) -> usize {
        self.sarc.len()
    }
}

/// A message text's bytes as plain UTF-8, its control tags left out, up to its terminator: in a UTF-8 file a byte
/// that is not UTF-8 is U+FFFD, in a UTF-16 file a lone surrogate.
#[must_use]
pub fn plain(text: &[u8], encoding: Encoding) -> String {
    let mut out = String::with_capacity(text.len());
    let mut i = 0;
    match encoding {
        Encoding::Utf8 => {
            while i < text.len() {
                let c = text[i];
                match c {
                    0 => break,
                    0x0E => {
                        // (a tag: group, type, the parameters' size, the parameters)
                        if text.len() - i < 7 {
                            break;
                        }
                        i += 7 + (usize::from(text[i + 5]) | usize::from(text[i + 6]) << 8);
                    }
                    // (a tag's end: group, type)
                    0x0F => i += 5,
                    _ => match utf8_at(&text[i..]) {
                        Some((k, cp)) => {
                            out.push(char::from_u32(cp).unwrap_or('\u{FFFD}'));
                            i += k;
                        }
                        None => {
                            out.push('\u{FFFD}');
                            i += 1;
                        }
                    },
                }
            }
        }
        Encoding::Utf16 => {
            while i + 1 < text.len() {
                let mut u = u32::from(u16::from_le_bytes([text[i], text[i + 1]]));
                if u == 0 {
                    break;
                }
                if u == 0x0E {
                    // (group, type and the size in units, then the parameters' bytes)
                    if text.len() - i < 8 {
                        break;
                    }
                    i += 8 + (usize::from(text[i + 6]) | usize::from(text[i + 7]) << 8);
                    continue;
                }
                if u == 0x0F {
                    i += 6;
                    continue;
                }
                i += 2;
                if (0xD800..=0xDBFF).contains(&u) && i + 1 < text.len() {
                    let lo = u32::from(u16::from_le_bytes([text[i], text[i + 1]]));
                    if (0xDC00..=0xDFFF).contains(&lo) {
                        u = 0x1_0000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                        i += 2;
                    }
                }
                out.push(char::from_u32(u).unwrap_or('\u{FFFD}'));
            }
        }
    }
    out
}

// ---- names

/// The text archive's code (`USen`, `EUfr`...) of a language: an archive's code as it is, or a language tag (`en`,
/// `en-GB`, `fr-CA`, `es-419`, `pt-BR`, `zh-Hans`... as the host names the game's languages; case not minded). `None`
/// for none.
#[must_use]
pub fn archive_code(language: &str) -> Option<&'static str> {
    const CODES: [&str; 16] = [
        "USen", "EUen", "EUfr", "USfr", "EUde", "EUit", "EUes", "USes", "USpt", "EUnl", "EUpl", "EUru", "JPja", "KRko",
        "CNzh", "TWzh",
    ];
    // (the host's languages, each its archive; then the short tags, each its main one)
    const TAGS: [(&str, &str); 31] = [
        ("en-US", "USen"),
        ("en-GB", "EUen"),
        ("fr", "EUfr"),
        ("fr-CA", "USfr"),
        ("de", "EUde"),
        ("it", "EUit"),
        ("es", "EUes"),
        ("es-419", "USes"),
        ("pt-BR", "USpt"),
        ("nl", "EUnl"),
        ("pl", "EUpl"),
        ("ru", "EUru"),
        ("ja", "JPja"),
        ("ko", "KRko"),
        ("zh-Hans", "CNzh"),
        ("zh-Hant", "TWzh"),
        ("en", "USen"),
        ("pt", "USpt"),
        ("fr-FR", "EUfr"),
        ("es-ES", "EUes"),
        ("es-MX", "USes"),
        ("de-DE", "EUde"),
        ("it-IT", "EUit"),
        ("ja-JP", "JPja"),
        ("ko-KR", "KRko"),
        ("zh-CN", "CNzh"),
        ("zh-TW", "TWzh"),
        ("zh", "CNzh"),
        ("ru-RU", "EUru"),
        ("nl-NL", "EUnl"),
        ("pl-PL", "EUpl"),
    ];
    CODES
        .iter()
        .copied()
        .find(|c| *c == language)
        .or_else(|| TAGS.iter().find(|(tag, _)| tag.eq_ignore_ascii_case(language)).map(|(_, code)| *code))
}

/// What [`name_ok`] checks a name as.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum NameKind {
    /// A table's name: letters and digits, 1 to 64.
    Table,
    /// A message file's path inside its archive: letters, digits, `_ - .` and `/`, 1 to 200, no part empty, `.` or
    /// `..`.
    MessageFile,
}

/// Whether `s` is a name of that kind.
#[must_use]
pub fn name_ok(s: &str, kind: NameKind) -> bool {
    let max = if kind == NameKind::Table { 64 } else { 200 };
    if s.is_empty() || s.len() > max {
        return false;
    }
    match kind {
        NameKind::Table => s.bytes().all(|c| c.is_ascii_alphanumeric()),
        NameKind::MessageFile => s.split('/').all(|part| {
            !part.is_empty()
                && part != "."
                && part != ".."
                && part.bytes().all(|c| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-' | b'.'))
        }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::byml::{Dict, Document, HashMap, Node};

    fn doc(root: Node) -> Vec<u8> {
        Document { big_endian: false, version: 7, root: Some(root) }.write().unwrap()
    }

    fn row(id: &str, life: i32) -> Node {
        let mut d = Dict::new();
        d.insert("__RowId", Node::string(id));
        d.insert("Life", Node::Int(life));
        Node::Dict(d)
    }

    #[test]
    fn formats_numbers_as_c_does() {
        assert_eq!(fmt_g(1.5, 9), "1.5");
        assert_eq!(fmt_g(0.0, 9), "0");
        assert_eq!(fmt_g(-0.0, 17), "-0");
        assert_eq!(fmt_g(100.0, 9), "100");
        assert_eq!(fmt_g(f64::from(0.1f32), 9), "0.100000001");
        assert_eq!(fmt_g(0.1, 17), "0.10000000000000001");
        assert_eq!(fmt_g(1e-5, 9), "1e-05");
        assert_eq!(fmt_g(123_456_789_012.0, 9), "1.23456789e+11");
        assert_eq!(fmt_g(0.0001, 9), "0.0001");
        assert_eq!(fmt_g(1e100, 17), "1e+100");
        assert_eq!(fmt_g(9.999_999_999_6, 9), "10");
        assert_eq!(fmt_g(-2.5e-7, 17), "-2.4999999999999999e-07");
    }

    #[test]
    fn a_table_finds_its_rows_in_any_order() {
        let data = doc(Node::Array(vec![row("Obj_B", 2), row("Obj_A", 1), Node::Int(5)]));
        let t = Table::new(data).unwrap();
        assert_eq!(t.rows(), 2);
        assert_eq!(t.key(0), Some(&b"Obj_A"[..]));
        assert_eq!(t.row(b"Obj_A").unwrap().unwrap(), r#"{"Life":1,"__RowId":"Obj_A"}"#);
        assert_eq!(t.row(b"Obj_C").unwrap(), None);
        assert_eq!(Table::new(doc(Node::Dict(Dict::new()))).unwrap_err(), ReadError::NotRows);
    }

    #[test]
    fn a_rows_string_is_read_in_place_whatever_the_rows_size() {
        let mut big = Dict::new();
        big.insert("__RowId", Node::string("Big"));
        big.insert("ActorName", Node::string("Small"));
        big.insert("Notes", Node::string(&"x".repeat(JSON + 1)));
        let t = Table::new(doc(Node::Array(vec![Node::Dict(big), row("Obj_A", 1)]))).unwrap();
        assert_eq!(t.row(b"Big"), Err(ReadError::RowTooLarge));
        assert_eq!(t.row_string(b"Big", b"ActorName").as_deref(), Some("Small"));
        assert_eq!(t.row_string(b"Obj_A", b"Life"), None, "no string");
        assert_eq!(t.row_string(b"Obj_A", b"ActorName"), None, "no such field");
        assert_eq!(t.row_string(b"Obj_C", b"ActorName"), None, "no such row");
    }

    #[test]
    fn values_as_json() {
        let mut d = Dict::new();
        d.insert("b", Node::Bool(true));
        d.insert("big", Node::Int64(1 << 60));
        d.insert("bin", Node::Binary(vec![1]));
        d.insert("f", Node::Float(0.5));
        d.insert("u", Node::UInt64(7));
        d.insert("nan", Node::Double(f64::NAN));
        d.insert("s", Node::String(b"q\"\x01\xFF".to_vec()));
        let mut h = HashMap::new();
        h.insert(9, Node::Null);
        d.insert("h", Node::Hash32(h));
        let json = doc_json(&doc(Node::Dict(d))).unwrap();
        assert_eq!(
            json,
            r#"{"b":true,"big":"1152921504606846976","bin":null,"f":0.5,"h":{"9":null},"nan":null,"s":"q\"\u0001\ufffd","u":7}"#
        );
        assert_eq!(
            doc_json_max(&doc(Node::Array(vec![Node::Int(1); 10])), 5),
            Err(ReadError::DocTooLarge { limited: true })
        );
        assert_eq!(json_string(b"a\\b"), r#""a\\b""#);
    }

    #[test]
    fn nesting_is_bounded() {
        let mut n = Node::Array(vec![]);
        for _ in 0..DEPTH {
            n = Node::Array(vec![n]);
        }
        assert_eq!(doc_json(&doc(n)), Err(ReadError::DocBroken));
    }

    fn placement(gyaml: &str, hash: u64, pos: Option<[f32; 3]>, dynamic: Option<Dict>) -> Node {
        let mut d = Dict::new();
        d.insert("Gyaml", Node::string(gyaml));
        d.insert("Hash", Node::UInt64(hash));
        if let Some(p) = pos {
            d.insert("Translate", Node::Array(p.iter().map(|&v| Node::Float(v)).collect()));
        }
        if let Some(dy) = dynamic {
            d.insert("Dynamic", Node::Dict(dy));
        }
        Node::Dict(d)
    }

    #[test]
    fn placements_in_parts() {
        let mut dy = Dict::new();
        dy.insert("Count", Node::Int(3));
        let mut a = placement("Obj_A", 0x11, Some([1.0, 2.5, -3.0]), Some(dy));
        if let Node::Dict(d) = &mut a {
            let f = |v: [f32; 3]| Node::Array(v.iter().map(|&x| Node::Float(x)).collect());
            d.insert("Rotate", f([0.0, std::f32::consts::PI, 0.0]));
            d.insert("Scale", f([2.0, 1.0, 0.5]));
        }
        let actors = vec![a, placement("Obj_B", 0, None, None), placement("Obj_C", 0x22, None, None)];
        let mut root = Dict::new();
        root.insert("Actors", Node::Array(actors));
        let data = doc(Node::Dict(root));
        let q = PlacementQuery {
            layer: "main",
            file: Some("Banc/x.bcett.byml.zs"),
            param: None,
            actor: None,
            whole: false,
        };
        let (mut json, mut count) = (String::new(), 0);
        placements_json(&data, &q, &mut json, &mut count).unwrap();
        assert_eq!(count, 2);
        assert_eq!(
            json,
            r#"{"id":"0000000000000011","actor":"Obj_A","layer":"main","file":"Banc/x.bcett.byml.zs","position":[1,2.5,-3],"rotation":[0,180,0],"scale":[2,1,0.5],"params":{"Count":3}},{"id":"0000000000000022","actor":"Obj_C","layer":"main","file":"Banc/x.bcett.byml.zs","position":[0,0,0],"rotation":[0,0,0],"scale":[1,1,1],"params":{}}"#
        );
        // in parts of one byte: one placement each
        let (mut json, mut count, mut next) = (String::new(), 0, 0);
        assert_eq!(placements_part(&data, &q, &mut next, 1, &mut json, &mut count), Ok(PartEnd::More));
        assert_eq!((count, next), (1, 1));
        assert_eq!(placements_part(&data, &q, &mut next, json.len() + 1, &mut json, &mut count), Ok(PartEnd::Done));
        assert_eq!(count, 2);
        // (#4048) a part never past a value's bytes: a big placement after a part's first starts the next part
        let named = |hash: u64, bytes: usize| {
            let mut a = placement("Obj_N", hash, None, None);
            if let Node::Dict(d) = &mut a {
                d.insert("Name", Node::string(&"n".repeat(bytes)));
            }
            a
        };
        let mut big = Dict::new();
        big.insert("Actors", Node::Array(vec![named(0x31, 60 << 10), named(0x32, 210 << 10)]));
        let big = doc(Node::Dict(big));
        let (mut json, mut count, mut next) = (String::new(), 0, 0);
        assert_eq!(placements_part(&big, &q, &mut next, 64 << 10, &mut json, &mut count), Ok(PartEnd::Full));
        assert_eq!((count, next), (1, 1));
        assert!(json.len() + 2 <= JSON);
        let (mut json, mut count) = (String::new(), 0);
        assert_eq!(placements_part(&big, &q, &mut next, 64 << 10, &mut json, &mut count), Ok(PartEnd::Done));
        assert_eq!(count, 1);
        assert!(json.len() + 2 <= JSON && json.len() > 200 << 10);
        // (#4048) and one placement alone whose part, its brackets counted, would pass a value's bytes is too large
        let edge = |bytes: usize| {
            let mut root = Dict::new();
            root.insert("Actors", Node::Array(vec![named(0x41, 0)]));
            let len = {
                let (mut json, mut count, mut next) = (String::new(), 0, 0);
                placements_part(&doc(Node::Dict(root)), &q, &mut next, 64 << 10, &mut json, &mut count).unwrap();
                json.len()
            };
            let mut root = Dict::new();
            root.insert("Actors", Node::Array(vec![named(0x41, bytes - len)]));
            let (mut json, mut count, mut next) = (String::new(), 0, 0);
            let r = placements_part(&doc(Node::Dict(root)), &q, &mut next, 64 << 10, &mut json, &mut count);
            (r, json.len())
        };
        assert_eq!(edge(JSON - 2), (Ok(PartEnd::Done), JSON - 2));
        assert_eq!(edge(JSON - 1).0, Err(ReadError::PlacementTooLarge));
        // (#4105 F24) a whole read whose next placement cannot write its start is too large, not a panic
        let mut root = Dict::new();
        root.insert("Actors", Node::Array(vec![named(0x51, 0)]));
        let first = {
            let (mut json, mut count) = (String::new(), 0);
            placements_json(&doc(Node::Dict(root)), &q, &mut json, &mut count).unwrap();
            json.len()
        };
        let mut root = Dict::new();
        root.insert("Actors", Node::Array(vec![named(0x51, PLACEMENTS_JSON - first - 4), named(0x52, 0)]));
        let (mut json, mut count) = (String::new(), 0);
        assert_eq!(
            placements_json(&doc(Node::Dict(root)), &q, &mut json, &mut count),
            Err(ReadError::PlacementsTooLarge)
        );
        // only those with the param, or of the actor
        let only = PlacementQuery { param: Some("Count"), ..q };
        let (mut json, mut count) = (String::new(), 0);
        placements_json(&data, &only, &mut json, &mut count).unwrap();
        assert_eq!(count, 1);
        let c = PlacementQuery { actor: Some("Obj_C"), ..q };
        let (mut json, mut count) = (String::new(), 0);
        placements_json(&data, &c, &mut json, &mut count).unwrap();
        assert!(json.starts_with(r#"{"id":"0000000000000022""#));
        // whole: Obj_B left out (a Hash of 0) fails the read, another actor's read alone does not
        let (mut json, mut count) = (String::new(), 0);
        let whole = PlacementQuery { whole: true, ..q };
        assert_eq!(placements_json(&data, &whole, &mut json, &mut count), Err(ReadError::PlacementBroken));
        let (mut json, mut count) = (String::new(), 0);
        placements_json(&data, &PlacementQuery { actor: Some("Obj_C"), ..whole }, &mut json, &mut count).unwrap();
        assert_eq!(count, 1);
    }

    /// The Progress catalogue counts a map's placements of one actor to name one by its rank: an actor of that name left
    /// out (no Hash, a Hash of 0, a Translate not three numbers) would move the next ones up a rank, onto another chest.
    /// Read whole, the map's read fails instead; read as mods read it, the others are given.
    #[test]
    fn a_placement_left_out_fails_a_whole_read() {
        let mut bad_at = Dict::new();
        bad_at.insert("Gyaml", Node::string("Chest"));
        bad_at.insert("Hash", Node::UInt64(0x20));
        bad_at.insert("Translate", Node::Array(vec![Node::Float(1.0)]));
        let mut no_hash = Dict::new();
        no_hash.insert("Gyaml", Node::string("Chest"));
        for left_out in [placement("Chest", 0, None, None), Node::Dict(bad_at), Node::Dict(no_hash)] {
            let actors = vec![placement("Chest", 0x10, None, None), left_out, placement("Chest", 0x30, None, None)];
            let mut root = Dict::new();
            root.insert("Actors", Node::Array(actors));
            let data = doc(Node::Dict(root));
            let q = PlacementQuery { layer: "static", file: None, param: None, actor: Some("Chest"), whole: false };
            let (mut json, mut count) = (String::new(), 0);
            placements_json(&data, &q, &mut json, &mut count).unwrap();
            assert_eq!(count, 2, "as mods read it: the others");
            let (mut json, mut count) = (String::new(), 0);
            let whole = PlacementQuery { whole: true, ..q };
            assert_eq!(placements_json(&data, &whole, &mut json, &mut count), Err(ReadError::PlacementBroken));
        }
    }

    #[test]
    fn placements_expose_links_as_lossless_hex_ids() {
        let mut actor = Dict::new();
        actor.insert("Gyaml", Node::string("Obj_A"));
        actor.insert("Hash", Node::UInt64(0x10));
        let link = |id| {
            let mut fields = Dict::new();
            fields.insert("Dst", Node::UInt64(id));
            Node::Dict(fields)
        };
        actor.insert("Links", Node::Array(vec![link(0xfedc_ba98_7654_3210), link(0), link(0x20)]));
        let mut root = Dict::new();
        root.insert("Actors", Node::Array(vec![Node::Dict(actor)]));
        let (mut json, mut count) = (String::new(), 0);
        placements_json(&doc(Node::Dict(root)), &PlacementQuery::default(), &mut json, &mut count).unwrap();
        assert_eq!(count, 1);
        assert!(json.contains(r#""links":["fedcba9876543210","0000000000000020"]"#), "{json}");
    }

    /// A made-up map screen's two files: `Meadow` (its child's and adult's maps, the adult's alternative listed),
    /// `Cave` (a dungeon), `Hill` (its adult map `Shared`, which a later place names too), `Bare` (no picture),
    /// `Late` (no capture of its rank) `Mist` (its child's map `Mist_Child`, which a later place names second,
    /// with no picture at its rank) and `Fog_Child`, named by two places of its own, the first with no picture
    /// (neither with a capture).
    fn map_screen() -> (Vec<u8>, Vec<u8>) {
        let strs = |v: &[&str]| Node::Array(v.iter().map(|s| Node::string(s)).collect());
        let place = |loc: &str, maps: &[&str], pics: &[&str], alt: Option<&str>| {
            let mut d = Dict::new();
            d.insert("LocationName", Node::string(loc));
            d.insert("BancName", strs(maps));
            d.insert("TextureName", strs(pics));
            if let Some(a) = alt {
                let mut c = Dict::new();
                c.insert("BancName", Node::string(a));
                d.insert("ChangeBancInfo", Node::Array(vec![Node::Dict(c)]));
            }
            Node::Dict(d)
        };
        let capture = |x: f32, z: i32, height: f32, dungeon: bool| {
            let mut cam = Dict::new();
            cam.insert("X", Node::Float(x));
            cam.insert("Y", Node::Int(50));
            cam.insert("Z", Node::Int(z));
            let mut d = Dict::new();
            d.insert("CameraPos", Node::Dict(cam));
            d.insert("Height", Node::Float(height));
            if dungeon {
                d.insert("IsDungeon", Node::Bool(true));
            }
            Node::Dict(d)
        };
        let mut menu = Dict::new();
        menu.insert(
            "MapMenuParamArray",
            Node::Array(vec![
                place(
                    "Meadow",
                    &["Meadow_Child", "Meadow_Adult"],
                    &["Meadow_Child_00", "Meadow_Adult_00", ""],
                    Some("Meadow_Adult_Alternative"),
                ),
                place("Cave", &["Cave", "Cave"], &["Cave", "Cave", ""], None),
                place("Hill", &["Hill_Child", "Shared"], &["Hill_Child_00", "Hill_Shared_00", ""], None),
                place("Shared", &["Shared", "Shared"], &["Shared_00", "Shared_00", ""], None),
                place("Mist", &["Mist_Child"], &["Mist_Shared_00"], None),
                place("Mist_Child", &["Other", "Mist_Child"], &["Other_00", ""], None),
                place("Bare", &["Bare_Child"], &[""], None),
                place("Late", &["Late_Child", "Hill_Child"], &["Late_Child_00", "Late_Hill_00", ""], None),
                place("Fog_Child", &["Fog_Child"], &[""], None),
                place("Fog_Child", &["Fog_Child"], &["Fog_Child_00"], None),
            ]),
        );
        let mut cap = Dict::new();
        cap.insert(
            "MapCaptureParamArray",
            Node::Array(vec![
                capture(10.5, -20, 100.0, false),
                capture(0.0, 0, 50.0, true),
                capture(1.0, 2, 30.0, false),
                capture(7.0, 8, 40.0, false),
                capture(3.0, 3, 20.0, false),
            ]),
        );
        (doc(Node::Dict(menu)), doc(Node::Dict(cap)))
    }

    #[test]
    fn a_maps_frame_is_its_places_picture_and_the_capture_of_the_same_rank() {
        let (menu, cap) = map_screen();
        let frame = |map: &str| map_frame(&menu, &cap, map).unwrap();
        let meadow = |picture: &str| MapFrame {
            location: "Meadow".into(),
            picture: picture.into(),
            x: 10.5,
            z: -20.0,
            depth: 100.0,
            dungeon: false,
        };
        assert_eq!(frame("Meadow_Child"), Some(meadow("Meadow_Child_00")));
        assert_eq!(frame("Meadow_Adult"), Some(meadow("Meadow_Adult_00")), "the adult's map, the adult's picture");
        assert_eq!(frame("Meadow_Adult_Alternative"), Some(meadow("Meadow_Adult_00")), "an alternative: its base's");
        assert_eq!(frame("Meadow_Child_Alternative"), None, "an alternative the place does not list");
        let shared = frame("Shared").unwrap();
        assert_eq!(
            (shared.location.as_str(), shared.picture.as_str()),
            ("Shared", "Shared_00"),
            "the place named as the map is, over an earlier place that lists it"
        );
        assert_eq!((shared.x, shared.z, shared.depth), (7.0, 8.0, 40.0));
        let mist = frame("Mist_Child").unwrap();
        assert_eq!(
            (mist.location.as_str(), mist.picture.as_str(), mist.x, mist.z),
            ("Mist", "Mist_Shared_00", 3.0, 3.0),
            "a place named as the map with no picture there keeps the earlier place that lists it with one"
        );
        let hill = frame("Hill_Child").unwrap();
        assert_eq!(
            (hill.location.as_str(), hill.picture.as_str(), hill.x, hill.z),
            ("Hill", "Hill_Child_00", 1.0, 2.0),
            "no place named as the map is: the first place that lists it"
        );
        let cave =
            MapFrame { location: "Cave".into(), picture: "Cave".into(), x: 0.0, z: 0.0, depth: 50.0, dungeon: true };
        assert_eq!(frame("Cave"), Some(cave), "a dungeon's: its pictures' stem");
        assert_eq!(frame("Bare_Child"), None, "no picture");
        assert_eq!(frame("Late_Child"), None, "no capture of its rank");
        assert_eq!(
            map_menu(&menu, "Late_Child").unwrap().map(|m| m.location),
            Some("Late".to_owned()),
            "its place without the capture"
        );
        assert_eq!(map_menu(&menu, "Bare_Child"), Ok(None), "no picture");
        assert_eq!(
            map_menu(&menu, "Fog_Child"),
            Ok(Some(MapMenu { location: "Fog_Child".into(), picture: "Fog_Child_00".into(), rank: 9 })),
            "a place named as the map with no picture gives way to a later one named so with one"
        );
        assert_eq!(frame("Nowhere"), None);
        assert_eq!(map_frame(b"nope", &cap, "Meadow_Child"), Err(ReadError::NotByml));
        assert_eq!(map_frame(&cap, &cap, "Meadow_Child"), Err(ReadError::NoMapList), "the capture is no menu");
        assert_eq!(map_frame(&menu, &menu, "Meadow_Child"), Err(ReadError::NoMapList), "the menu is no capture");
    }

    #[test]
    fn a_frames_edges_are_its_middle_and_extents_as_the_picture_lies() {
        let mut f =
            MapFrame { location: "M".into(), picture: "M_00".into(), x: 10.5, z: -20.0, depth: 100.0, dungeon: false };
        // (a picture twice as wide as high: it shows 200 m across, 100 m along Z)
        let (l, r, t, b) = (-89.5, 110.5, -70, 30);
        let edges = format!(r#""left":{l},"right":{r},"top":{t},"bottom":{b}"#);
        let whole = r#""drawn":{"left":0,"top":0,"right":1,"bottom":1}"#;
        assert_eq!(
            f.json(200, 100, None, None, &[]).unwrap(),
            format!(r#"{{"location":"M","picture":"M_00",{edges},{whole},"floors":[]}}"#)
        );
        assert!(
            f.json(200, 100, Some([0.25, 0.1, 0.75, 0.9]), None, &[])
                .unwrap()
                .contains(r#""drawn":{"left":0.25,"top":0.1,"right":0.75,"bottom":0.9}"#)
        );
        assert_eq!(f.json(0, 100, None, None, &[]), None);
        // (a dungeon's: its capture's Height is its picture's width, 100 m, so it shows 50 m along Z)
        f.dungeon = true;
        let (l, r, t, b) = (-39.5, 60.5, -45, 5);
        let edges = format!(r#""left":{l},"right":{r},"top":{t},"bottom":{b}"#);
        let floor = |name: &str, back: Option<&str>, main: Option<&str>| MapFloor {
            name: name.into(),
            back: back.map(Into::into),
            main: main.map(Into::into),
            y: None,
            places: Vec::new(),
            rooms: Vec::new(),
        };
        let floors = [
            MapFloor {
                y: Some(12.5),
                places: vec![0x11, 0xfedc_ba98_7654_3210],
                rooms: vec![0, 3],
                ..floor("1F", Some("M_1F_Back"), None)
            },
            floor("B1", None, Some("M_B1_Main")),
        ];
        let listed = concat!(
            r#"[{"name":"1F","back":"M_1F_Back","main":null,"y":12.5,"#,
            r#""places":["0000000000000011","fedcba9876543210"],"rooms":[0,3]},"#,
            r#"{"name":"B1","back":null,"main":"M_B1_Main","y":null,"places":[],"rooms":[]}]"#
        );
        assert_eq!(
            f.json(200, 100, None, Some("M_All"), &floors).unwrap(),
            format!(r#"{{"location":"M","picture":"M_All",{edges},{whole},"floors":{listed}}}"#)
        );
        let none = f.json(200, 100, None, None, &[]).unwrap();
        assert!(none.contains(r#""picture":null"#), "a dungeon with no whole picture");
    }

    #[test]
    fn a_maps_drawn_part_is_its_opaque_pixels_box() {
        // (4 x 3: a glow too see-through at (0, 0), the map's pixels at (1, 1) and (2, 2))
        let mut px = vec![0u8; 4 * 3 * 4];
        let mut set = |x: usize, y: usize, a: u8| px[(y * 4 + x) * 4 + 3] = a;
        set(0, 0, DRAWN_ALPHA - 1);
        set(1, 1, DRAWN_ALPHA);
        set(2, 2, 255);
        assert_eq!(drawn_part(4, 3, &px), Some([0.25, 1.0 / 3.0, 0.75, 1.0]));
        px[(4 + 3) * 4 + 3] = 255;
        assert_eq!(
            drawn_part(4, 3, &px),
            Some([0.25, 1.0 / 3.0, 1.0, 1.0]),
            "a row's last pixel drawn, kept past the rows after"
        );
        assert_eq!(drawn_part(4, 3, &[0; 48]), None, "nothing drawn");
        assert_eq!(drawn_part(4, 3, &px[4..]), None, "not the picture's size");
        assert_eq!(drawn_part(0, 0, &[]), None);
    }

    #[test]
    fn a_dungeons_floors_are_the_pictures_the_game_has_top_to_bottom() {
        let has = |names: &'static [&'static str]| move |n: &str| names.contains(&n);
        let (all, floors) = dungeon_floors(
            "Cave",
            has(&[
                "Cave_All",
                "Cave_B2_Back",
                "Cave_B2_Main",
                "Cave_1F_Back",
                "Cave_1F_State00_Main",
                "Cave_1F_State01_Main",
                "Cave_3F_State00_Back",
                "Cave_3F_Lv1_State00_Main",
                "Cave_2F_Grad",
                "Other_1F_Back",
            ]),
        );
        assert_eq!(all.as_deref(), Some("Cave_All"));
        let f = |name: &str, back: Option<&str>, main: Option<&str>| MapFloor {
            name: name.into(),
            back: back.map(Into::into),
            main: main.map(Into::into),
            y: None,
            places: Vec::new(),
            rooms: Vec::new(),
        };
        assert_eq!(
            floors,
            [
                f("3F", Some("Cave_3F_State00_Back"), Some("Cave_3F_Lv1_State00_Main")),
                f("1F", Some("Cave_1F_Back"), Some("Cave_1F_State00_Main")),
                f("B2", Some("Cave_B2_Back"), Some("Cave_B2_Main")),
            ],
            "the floors it has pictures of, top to bottom; a gradient alone is no floor"
        );
        assert_eq!(dungeon_floors("Nowhere", has(&["Cave_All"])), (None, Vec::new()));
    }

    #[test]
    fn a_dungeons_floors_get_their_heights_places_and_rooms_from_its_maps_file() {
        // (a made-up dungeons' maps file: `Cave`'s floors B1 (-1) to 2F (1), the last with no picture; `Other`'s)
        let placed = |ids: &[u64]| {
            let item = |id: u64| {
                let mut d = Dict::new();
                d.insert("InstanceID", Node::UInt64(id));
                d.insert("Trans", Node::Array(vec![Node::Float(0.0); 3]));
                Node::Dict(d)
            };
            Node::Array(ids.iter().map(|&id| item(id)).collect())
        };
        let level = |y: f32, chests: &[u64], tokens: &[u64]| {
            let mut d = Dict::new();
            d.insert("TransY", Node::Float(y));
            d.insert("Chest", placed(chests));
            d.insert("Token", placed(tokens));
            d.insert("Count", Node::Int(2));
            Node::Dict(d)
        };
        let room = |on: &[i32]| {
            let mut d = Dict::new();
            d.insert("Floor", Node::Array(on.iter().map(|&n| Node::Int(n)).collect()));
            Node::Dict(d)
        };
        let mut cave = Dict::new();
        cave.insert("MinFloor", Node::Int(-1));
        cave.insert(
            "Floor",
            Node::Array(vec![
                level(80.0, &[0x10], &[0x20, 0x22]),
                level(95.5, &[0xfedc_ba98_7654_3210], &[]),
                level(110.0, &[0x30], &[]),
            ]),
        );
        cave.insert(
            "Room",
            Node::Array(vec![room(&[0]), room(&[-1, 0]), Node::Dict(Dict::new()), room(&[1]), room(&[-1])]),
        );
        let mut root = Dict::new();
        root.insert("Cave", Node::Dict(cave));
        root.insert("Other", Node::Dict(Dict::new()));
        // (floor numbers no floor of the map screen has: none named)
        let mut far = Dict::new();
        far.insert("MinFloor", Node::Float(1e30));
        far.insert("Floor", Node::Array(vec![level(1.0, &[0x40], &[])]));
        far.insert("Room", Node::Array(vec![room(&[i32::MIN, i32::MAX])]));
        root.insert("Far", Node::Dict(far));
        let file = doc(Node::Dict(root));
        let pictured = |name: &str| MapFloor {
            name: name.into(),
            back: Some(format!("Cave_{name}_Back")),
            main: None,
            y: None,
            places: Vec::new(),
            rooms: Vec::new(),
        };
        let mut floors = [pictured("1F"), pictured("B1")];
        floor_params(&file, "Cave", &mut floors).unwrap();
        assert_eq!(
            floors,
            [
                MapFloor { y: Some(95.5), places: vec![0xfedc_ba98_7654_3210], rooms: vec![0, 1], ..pictured("1F") },
                MapFloor { y: Some(80.0), places: vec![0x10, 0x20, 0x22], rooms: vec![1, 4], ..pictured("B1") },
            ],
            "the file's floor N the floor named for it, its lists' every placement; a floor with no picture left out"
        );
        let mut floors = [pictured("1F")];
        floor_params(&file, "Other", &mut floors).unwrap();
        floor_params(&file, "Nowhere", &mut floors).unwrap();
        floor_params(&file, "Far", &mut floors).unwrap();
        assert_eq!(floors, [pictured("1F")], "a map the file gives no floors of, does not name, or numbers past them");
        assert_eq!(floor_params(b"nope", "Cave", &mut floors), Err(ReadError::NotByml));
    }

    /// A made-up maps file: `Cave`'s page (floors B1 and 1F, four rooms, an icon, a Gold Skulltula, an entrance, the
    /// player's icon and an area of its whole, a door, an entrance and a stone tablet of a floor, a room's entrance and
    /// area, keys of other types and keys the read does not give among them) and `Field`'s (a bare area's).
    fn maps_file() -> Vec<u8> {
        let vec3 = |a: f32, b: f32, c: f32| Node::Array(vec![Node::Float(a), Node::Float(b), Node::Float(c)]);
        let dict = |pairs: Vec<(&str, Node)>| {
            let mut d = Dict::new();
            for (k, v) in pairs {
                d.insert(k, v);
            }
            Node::Dict(d)
        };
        let chest = |id: u64, x: f32| dict(vec![("InstanceID", Node::UInt64(id)), ("Trans", vec3(x, 0.5, -2.0))]);
        let entrance = |id: u64, location: &str| {
            dict(vec![
                ("InstanceID", Node::UInt64(id)),
                ("IconType", Node::Int(2)),
                ("IconRotate", Node::Int(180)),
                ("Location", Node::string(location)),
                ("Trans", vec3(0.0, 106.0, 49.25)),
                ("IsVisible", Node::Bool(true)),
            ])
        };
        let b1 = dict(vec![
            ("TransY", Node::Float(-12.5)),
            ("TBox", Node::Array(vec![chest(0xfedc_ba98_7654_3210, 1.0), Node::Int(7), chest(0x11, 2.25)])),
            ("Torch", Node::Array(vec![chest(0x99, 0.0)])),
            ("CollectHeart", Node::Array(Vec::new())),
            (
                "Door",
                Node::Array(vec![dict(vec![
                    ("InstanceID", Node::UInt64(0x5a8c_fa72_09e9_d54c)),
                    ("Trans", vec3(-17.25, 88.0, -7.5)),
                    ("Rotate", vec3(0.0, -1.5, 0.0)),
                    ("IsBossRoom", Node::Bool(true)),
                    ("IsChainLocked", Node::Bool(false)),
                    ("ChainLockHash", Node::UInt64(0)),
                ])]),
            ),
            ("EntranceAnchor", Node::Array(vec![entrance(0x3745_2559_82b2_b5ad, "KakarikoVillage")])),
            ("PlayerIconAnchor", Node::Array(Vec::new())),
            (
                "StoneTablet",
                Node::Array(vec![dict(vec![
                    ("InstanceID", Node::UInt64(0xc29a_8885_a52e_e860)),
                    ("Trans", vec3(-6.0, 107.5, -4.5)),
                    ("WaterLevelChange", Node::Int(1)),
                ])]),
            ),
        ]);
        let page = dict(vec![
            ("MapMode", Node::Int(2)),
            ("MinFloor", Node::Int(-1)),
            ("FloorNum", Node::Int(2)),
            ("BossRoomId", Node::string("not an int")),
            (
                "Facility",
                Node::Array(vec![dict(vec![
                    ("InstanceID", Node::UInt64(0x0123_4567_89ab_cdef)),
                    ("IconType", Node::Int(5)),
                    ("GameDataHashName", Node::string("IsGet.Fairy")),
                    ("Trans", vec3(10.0, 20.0, 30.0)),
                    ("HeartPieceHash0", Node::UInt64(0)),
                    ("HeartPieceHash1", Node::UInt64(u64::MAX)),
                ])]),
            ),
            (
                "CollectSign",
                Node::Array(vec![dict(vec![
                    ("InstanceID", Node::Int64(0x42)),
                    ("Trans", vec3(1.0, 2.0, 3.0)),
                    ("OriginTrans", Node::Array(vec![Node::Float(1.0), Node::Float(2.0)])),
                    ("IsUseOriginTrans", Node::Bool(true)),
                    ("IsInBox", Node::Int(1)),
                ])]),
            ),
            ("EntranceAnchor", Node::Array(vec![entrance(0x0904_c323_b97d_56e1, "")])),
            (
                "PlayerIconAnchor",
                Node::Array(vec![dict(vec![
                    ("InstanceID", Node::UInt64(0x5b77_4eb0_8599_8581)),
                    ("Trans", vec3(-4.0, 103.0, -10.0)),
                    ("Rotate", vec3(3.0, -0.75, 3.0)),
                ])]),
            ),
            (
                "CenterTrans",
                Node::Array(vec![dict(vec![
                    ("AreaID", Node::Int(1)),
                    ("RoomNo", Node::Int(-1)),
                    ("Trans", vec3(10.0, 100.5, -60.0)),
                    ("ZoomScale", Node::Float(2.5)),
                ])]),
            ),
            ("Floor", Node::Array(vec![b1, Node::Null])),
            (
                "Room",
                Node::Array(vec![
                    dict(vec![
                        ("Floor", Node::Array(vec![Node::Int(-1), Node::Int(0)])),
                        ("CenterTrans", vec3(0.0, -5.0, 4.5)),
                        ("ZoomScale", Node::Float(1.5)),
                        ("IsInvisibleMiniMap", Node::Bool(false)),
                        ("Entrance", Node::Array(vec![chest(0x3f9c_ac38_80c4_f1cc, 16.5)])),
                        (
                            "AreaAnchor",
                            Node::Array(vec![dict(vec![
                                ("AreaID", Node::Int(2)),
                                ("Trans", vec3(0.0, 102.0, -20.0)),
                                ("ZoomScale", Node::Float(0.75)),
                            ])]),
                        ),
                    ]),
                    dict(vec![("Floor", Node::Array(vec![Node::Float(0.5)])), ("ZoomScale", Node::UInt(u32::MAX))]),
                    dict(vec![("ZoomScale", Node::Double(0.1))]),
                    dict(vec![("Floor", Node::string("no floors")), ("Entrance", Node::Array(vec![Node::Int(3)]))]),
                ]),
            ),
        ]);
        doc(dict(vec![("Cave", page), ("Field", dict(vec![("MapMode", Node::Int(0))]))]))
    }

    #[test]
    fn a_map_page_gives_its_lists_floors_and_rooms_by_the_files_own_keys() {
        let file = maps_file();
        let menu = MapMenu { location: "Cave".into(), picture: "Cave".into(), rank: 0 };
        let frame =
            MapFrame { location: "Cave".into(), picture: "Cave".into(), x: 0.1, z: -2.0, depth: 80.0, dungeon: true };
        let dungeon = MapDungeon { param: "Cave".into(), name: Some("Cave".into()), field: false };
        let at = MapPage { menu: Some(&menu), frame: Some(&frame), dungeon: Some(&dungeon) };
        let json = map_param(&file, "Cave", &at).unwrap().unwrap();
        let expected = concat!(
            r#"{"page":"Cave","file":"Banc/BancBasedResource/MapParam.byml.zs","MapMode":2,"MinFloor":-1,"#,
            r#""FloorNum":2,"#,
            r#""Facility":[{"InstanceID":"0123456789abcdef","IconType":5,"GameDataHashName":"IsGet.Fairy","#,
            r#""Trans":[10,20,30],"HeartPieceHash0":"0000000000000000","HeartPieceHash1":"ffffffffffffffff"}],"#,
            r#""CollectSign":[{"InstanceID":"0000000000000042","Trans":[1,2,3],"IsUseOriginTrans":true}],"#,
            r#""EntranceAnchor":[{"InstanceID":"0904c323b97d56e1","IconType":2,"IconRotate":180,"Location":"","#,
            r#""Trans":[0,106,49.25],"IsVisible":true}],"#,
            r#""PlayerIconAnchor":[{"InstanceID":"5b774eb085998581","Trans":[-4,103,-10],"Rotate":[3,-0.75,3]}],"#,
            r#""CenterTrans":[{"AreaID":1,"RoomNo":-1,"Trans":[10,100.5,-60],"ZoomScale":2.5}],"#,
            r#""Floor":[{"name":"B1","TransY":-12.5,"CollectHeart":[],"#,
            r#""TBox":[{"InstanceID":"fedcba9876543210","Trans":[1,0.5,-2]},null,"#,
            r#"{"InstanceID":"0000000000000011","Trans":[2.25,0.5,-2]}],"#,
            r#""Door":[{"InstanceID":"5a8cfa7209e9d54c","Trans":[-17.25,88,-7.5],"Rotate":[0,-1.5,0],"#,
            r#""IsBossRoom":true,"IsChainLocked":false,"ChainLockHash":"0000000000000000"}],"#,
            r#""EntranceAnchor":[{"InstanceID":"3745255982b2b5ad","IconType":2,"IconRotate":180,"#,
            r#""Location":"KakarikoVillage","Trans":[0,106,49.25],"IsVisible":true}],"PlayerIconAnchor":[],"#,
            r#""StoneTablet":[{"InstanceID":"c29a8885a52ee860","Trans":[-6,107.5,-4.5],"WaterLevelChange":1}]},"#,
            r#"null],"#,
            r#""Room":[{"Floor":[-1,0],"CenterTrans":[0,-5,4.5],"ZoomScale":1.5,"IsInvisibleMiniMap":false,"#,
            r#""Entrance":[{"InstanceID":"3f9cac3880c4f1cc","Trans":[16.5,0.5,-2]}],"#,
            r#""AreaAnchor":[{"AreaID":2,"Trans":[0,102,-20],"ZoomScale":0.75}]},"#,
            r#"{"ZoomScale":4294967295},{"ZoomScale":0.10000000000000001},{"Entrance":[null]}],"#,
            r#""menu":{"location":"Cave","picture":"Cave"},"#,
            r#""capture":{"x":0.10000000000000001,"z":-2,"height":80,"dungeon":true},"#,
            r#""dungeon":{"param":"Cave","name":"Cave","field":false}}"#
        );
        assert_eq!(json, expected);
        let v: serde_json::Value = serde_json::from_str(&json).unwrap();
        assert_eq!(v["Floor"][0]["TBox"][2]["InstanceID"], "0000000000000011", "an item's index is the file's");
        assert_eq!(v["Room"][0]["Entrance"][0]["InstanceID"], "3f9cac3880c4f1cc", "a room's entrance, its placement");
        assert_eq!(
            v["Room"][3],
            serde_json::json!({ "Entrance": [null] }),
            "a room with none of its values, its lists"
        );
        assert_eq!(v["Room"][1]["ZoomScale"].as_u64(), Some(u64::from(u32::MAX)), "a uint read back whole");
        assert_eq!(v["Room"][2]["ZoomScale"].as_f64(), Some(0.1), "a double read back whole");
        assert_eq!(v["capture"]["x"].as_f64(), Some(0.1));
        let float = MapFrame { x: f64::from(0.1f32), ..frame.clone() };
        let at = MapPage { menu: Some(&menu), frame: Some(&float), dungeon: None };
        let json = map_param(&file, "Cave", &at).unwrap().unwrap();
        assert!(json.contains(r#""capture":{"x":0.10000000149011612,"#), "a capture that a float holds, whole: {json}");
        let menu = MapMenu { location: "Field".into(), picture: "Field_00".into(), rank: 3 };
        let bare = map_param(&file, "Field", &MapPage { menu: Some(&menu), frame: None, dungeon: None });
        assert_eq!(
            bare.unwrap().unwrap(),
            concat!(
                r#"{"page":"Field","file":"Banc/BancBasedResource/MapParam.byml.zs","MapMode":0,"#,
                r#""menu":{"location":"Field","picture":"Field_00"},"capture":null,"dungeon":null}"#
            ),
            "the lists a page lacks left out; a place with no capture has its menu"
        );
    }

    #[test]
    fn a_map_page_the_file_lacks_is_none_and_a_broken_or_large_one_an_error() {
        let at = MapPage { menu: None, frame: None, dungeon: None };
        assert_eq!(map_param(&maps_file(), "Nowhere", &at), Ok(None));
        assert_eq!([has_map_page(&maps_file(), "Cave"), has_map_page(&maps_file(), "Nowhere")], [Ok(true), Ok(false)]);
        assert_eq!(has_map_page(b"nope", "Cave"), Err(ReadError::NotByml));
        assert_eq!(map_param(b"nope", "Cave", &at), Err(ReadError::NotByml));
        assert_eq!(map_param(&doc(Node::Array(Vec::new())), "Cave", &at), Err(ReadError::NoMapPages));
        let mut root = Dict::new();
        root.insert("Cave", Node::Int(1));
        assert_eq!(map_param(&doc(Node::Dict(root)), "Cave", &at), Ok(None), "a page that is no dictionary");
        // (a page past the cap: LimitError, never a part of it)
        let chest = || {
            let mut d = Dict::new();
            d.insert("InstanceID", Node::UInt64(u64::MAX));
            d.insert("Trans", Node::Array(vec![Node::Float(123_456.79); 3]));
            Node::Dict(d)
        };
        let mut page = Dict::new();
        page.insert("TBox", Node::Array((0..JSON / 64).map(|_| chest()).collect()));
        let mut root = Dict::new();
        root.insert("Cave", Node::Dict(page));
        assert_eq!(map_param(&doc(Node::Dict(root)), "Cave", &at), Err(ReadError::DocTooLarge { limited: false }));
        // (one list of ints, or one string, past the cap: the same, made no further than the cap)
        let page = |key: &str, v: Node| {
            let mut room = Dict::new();
            room.insert(key, v);
            let mut page = Dict::new();
            page.insert(if key == "Floor" { "Room" } else { "Facility" }, Node::Array(vec![Node::Dict(room)]));
            let mut root = Dict::new();
            root.insert("Cave", Node::Dict(page));
            doc(Node::Dict(root))
        };
        let ints = page("Floor", Node::Array(vec![Node::Int(-1_000_000); JSON / 8]));
        assert_eq!(map_param(&ints, "Cave", &at), Err(ReadError::DocTooLarge { limited: false }));
        let long = page("GameDataHashName", Node::string(&"x".repeat(JSON)));
        assert_eq!(map_param(&long, "Cave", &at), Err(ReadError::DocTooLarge { limited: false }));
        // (an array too long to write but of another type: left out, as a value of another type is, not LimitError)
        let bools = page("Floor", Node::Array(vec![Node::Bool(true); JSON]));
        let json = map_param(&bools, "Cave", &at).unwrap().unwrap();
        assert!(json.contains(r#""Room":[{}]"#), "{}", &json[..json.len().min(200)]);
    }

    #[test]
    fn a_map_files_root_is_looked_through_on_the_same_steps_and_never_scans_a_long_key() {
        let at = MapPage { menu: None, frame: None, dungeon: None };
        // (a root of 70000 pages: a 63-letter page's lookup compares 64 steps an entry, past MAP_STEPS)
        let mut root = Dict::new();
        for i in 0..70_000 {
            root.insert(format!("Page{i:05}").as_str(), Node::Int(i));
        }
        let file = doc(Node::Dict(root));
        let page = "P".repeat(63);
        assert_eq!(map_param(&file, &page, &at), Err(ReadError::MapPageTooLong));
        assert_eq!(has_map_page(&file, &page), Err(ReadError::MapPageTooLong));
        assert_eq!(
            has_map_page(&file, "Page00001"),
            Ok(false),
            "a short page's lookup within its steps (no dictionary)"
        );
        // (a 1 MiB key is compared no further than the page asked for)
        let mut root = Dict::new();
        root.insert("A".repeat(1 << 20).as_str(), Node::Int(1));
        root.insert("Cave", Node::Dict(Dict::new()));
        let file = doc(Node::Dict(root));
        let (x, r) = Doc::open(&file).unwrap();
        assert_eq!(x.key(x.rd(r as usize + 4, 3)).map(<[u8]>::len), Some(1 << 20), "the long key first");
        assert_eq!(has_map_page(&file, "Cave"), Ok(true));
        assert_eq!(map_param(&file, "Nowhere", &at), Ok(None));
        // (a key longer than the steps: its end looked for no further than they go, so MapPageTooLong whether it
        //  ends past them or never does, not a whole scan and DocBroken)
        let mut root = Dict::new();
        root.insert("A".repeat(MAP_STEPS + 16).as_str(), Node::Int(1));
        root.insert("Cave", Node::Dict(Dict::new()));
        let mut file = doc(Node::Dict(root));
        assert_eq!(has_map_page(&file, "Cave"), Err(ReadError::MapPageTooLong));
        let (x, _) = Doc::open(&file).unwrap();
        let (start, span) = x.table_raw(x.h.keys, x.h.nkeys, 0).unwrap();
        assert_eq!(file[start + MAP_STEPS + 16], 0, "the long key's end");
        file[start..start + span].iter_mut().filter(|c| **c == 0).for_each(|c| *c = b'A');
        assert_eq!(has_map_page(&file, "Cave"), Err(ReadError::MapPageTooLong));
        assert_eq!(map_param(&file, "Cave", &at), Err(ReadError::MapPageTooLong));
    }

    #[test]
    fn a_map_page_whose_lists_point_at_one_big_entry_stops_at_its_steps() {
        let at = MapPage { menu: None, frame: None, dungeon: None };
        // (a thousand chests, each moved to point at one entry of 5000 keys the read does not give: a little JSON,
        //  some 30 million keys looked at)
        let mut big = Dict::new();
        for i in 0..5000 {
            big.insert(format!("Key{i:04}").as_str(), Node::Int(i));
        }
        let mut page = Dict::new();
        page.insert("TBox", Node::Array((0..1000).map(Node::Int).collect()));
        page.insert("Big", Node::Dict(big));
        let mut root = Dict::new();
        root.insert("Cave", Node::Dict(page));
        let mut file = doc(Node::Dict(root));
        let (x, root) = Doc::open(&file).unwrap();
        let Some((0xC1, cave)) = x.dict_get(root, b"Cave") else { panic!("no page") };
        let Some((0xC1, big)) = x.dict_get(cave, b"Big") else { panic!("no entry") };
        let Some((0xC0, tbox)) = x.dict_get(cave, b"TBox") else { panic!("no list") };
        let a = Items::at(&x, tbox).unwrap();
        for i in 0..a.n {
            file[a.types + i] = 0xC1;
            file[a.vals + 4 * i..a.vals + 4 * i + 4].copy_from_slice(&big.to_le_bytes());
        }
        assert_eq!(map_param(&file, "Cave", &at), Err(ReadError::MapPageTooLong));
    }

    /// Where the entry of `key` in the dictionary at `dict` of `data` is.
    fn entry_of(data: &[u8], dict: u32, key: &[u8]) -> usize {
        let x = Doc::open(data).unwrap().0;
        let n = x.rd(dict as usize + 1, 3) as usize;
        (0..n).map(|i| dict as usize + 4 + 8 * i).find(|&e| x.key(x.rd(e, 3)) == Some(key)).unwrap()
    }

    /// `data` with the value word of `key` in the dictionary at `dict` set to `to` (an offset outside the file).
    fn set_value(data: &mut [u8], dict: u32, key: &[u8], to: u32) {
        let e = entry_of(data, dict, key);
        data[e + 4..e + 8].copy_from_slice(&to.to_le_bytes());
    }

    /// A Master Quest map (`<map>_MQ`) that no place names has its normal quest's map's place and capture (the mod
    /// that asked, #4048, matched them so); one a place names is its own; a map without the tail, or the tail alone,
    /// is not.
    #[test]
    fn a_master_quest_maps_place_is_its_normal_quests() {
        let (menu, cap) = map_screen();
        assert_eq!(master_quest_base("Cave_MQ"), Some("Cave"));
        assert_eq!(
            [master_quest_base("Cave"), master_quest_base("_MQ"), master_quest_base("Cave_MQ_Child")],
            [None; 3]
        );
        assert_eq!(map_frame(&menu, &cap, "Cave_MQ").unwrap(), map_frame(&menu, &cap, "Cave").unwrap());
        assert!(map_frame(&menu, &cap, "Cave_MQ").unwrap().is_some());
        assert_eq!(map_menu(&menu, "Meadow_Child_MQ").unwrap().map(|m| m.picture), Some("Meadow_Child_00".into()));
        assert_eq!(map_menu(&menu, "Nowhere_MQ"), Ok(None));
        assert_eq!(map_menu(&menu, "_MQ"), Ok(None));
        // (a place that names the Master Quest map itself: its own)
        let strs = |v: &[&str]| Node::Array(v.iter().map(|s| Node::string(s)).collect());
        let mut own = Dict::new();
        own.insert("LocationName", Node::string("CaveMaster"));
        own.insert("BancName", strs(&["Cave_MQ"]));
        own.insert("TextureName", strs(&["Cave_MQ_Pic"]));
        let mut root = Dict::new();
        root.insert("MapMenuParamArray", Node::Array(vec![Node::Dict(own)]));
        let named = map_menu(&doc(Node::Dict(root)), "Cave_MQ").unwrap().unwrap();
        assert_eq!((named.location.as_str(), named.picture.as_str()), ("CaveMaster", "Cave_MQ_Pic"));
    }

    /// A page read from Master Quest's maps file names that file, a typed patch's target.
    #[test]
    fn a_map_page_names_the_file_it_was_read_from() {
        let at = MapPage { menu: None, frame: None, dungeon: None };
        let json = map_param_in(&maps_file(), MAP_PARAM_MQ_FILE, "Field", &at).unwrap().unwrap();
        assert_eq!(
            json,
            r#"{"page":"Field","file":"AoC1/Banc/BancBasedResource/MapParam.byml.zs","MapMode":0,"menu":null,"capture":null,"dungeon":null}"#
        );
        assert_eq!(
            map_param(&maps_file(), "Field", &at).unwrap().unwrap().replace(MAP_PARAM_FILE, MAP_PARAM_MQ_FILE),
            json
        );
    }

    /// Every page of a maps file, in the file's order: a key whose value is no dictionary, or that is no page's name
    /// (`mapParam` takes 1 to 63 letters, digits and `_`), is left out; a root that is no dictionary, or a page that
    /// does not fit, is an error.
    #[test]
    fn a_maps_files_pages_are_its_roots_dictionaries_by_name() {
        assert_eq!(map_page_names(&maps_file()), Ok(vec!["Cave".to_owned(), "Field".to_owned()]));
        let (l63, l64) = ("L".repeat(63), "L".repeat(64));
        let mut root = Dict::new();
        for k in ["Zed_MQ", "Alpha", "Not/A/Page", "", l63.as_str(), l64.as_str()] {
            root.insert(k, Node::Dict(Dict::new()));
        }
        root.insert("Number", Node::Int(3));
        let names = map_page_names(&doc(Node::Dict(root))).unwrap();
        let mut want = vec!["Zed_MQ".to_owned(), "Alpha".to_owned(), "L".repeat(63)];
        // (the writer's order is the dictionary's: the names compared as a set, the order checked on maps_file)
        want.sort();
        let mut got = names.clone();
        got.sort();
        assert_eq!(got, want, "{names:?}");
        assert_eq!(map_page_names(b"nope"), Err(ReadError::NotByml));
        assert_eq!(map_page_names(&doc(Node::Array(Vec::new()))), Err(ReadError::NoMapPages));
    }

    /// What `content.read.mapPages` answers: each page's name, file, place and capture.
    #[test]
    fn the_map_pages_list_gives_each_pages_file_place_and_capture() {
        let menu = MapMenu { location: "Cave".into(), picture: "Cave".into(), rank: 1 };
        let frame =
            MapFrame { location: "Cave".into(), picture: "Cave".into(), x: 0.5, z: -2.0, depth: 80.0, dungeon: true };
        let pages = [
            MapPageEntry { page: "Field", file: MAP_PARAM_FILE, menu: None, frame: None },
            MapPageEntry { page: "Cave_MQ", file: MAP_PARAM_MQ_FILE, menu: Some(&menu), frame: Some(&frame) },
        ];
        assert_eq!(
            map_pages_json(&pages).unwrap(),
            concat!(
                r#"[{"page":"Field","file":"Banc/BancBasedResource/MapParam.byml.zs","menu":null,"capture":null},"#,
                r#"{"page":"Cave_MQ","file":"AoC1/Banc/BancBasedResource/MapParam.byml.zs","#,
                r#""menu":{"location":"Cave","picture":"Cave"},"capture":{"x":0.5,"z":-2,"height":80,"dungeon":true}}]"#
            )
        );
        assert_eq!(map_pages_json(&[]).unwrap(), "[]");
        let long = "P".repeat(63);
        let many: Vec<MapPageEntry<'_>> = (0..JSON / 64)
            .map(|_| MapPageEntry { page: &long, file: MAP_PARAM_FILE, menu: None, frame: None })
            .collect();
        assert_eq!(map_pages_json(&many), Err(ReadError::DocTooLarge { limited: false }));
    }

    #[test]
    fn a_map_page_whose_offsets_leave_the_file_is_broken() {
        let at = MapPage { menu: None, frame: None, dungeon: None };
        let file = maps_file();
        let (x, root) = Doc::open(&file).unwrap();
        let Some((0xC1, cave)) = x.dict_get(root, b"Cave") else { panic!("no page") };
        let Some((0xC0, floors)) = x.dict_get(cave, b"Floor") else { panic!("no floors") };
        let b1 = items(&x, floors).unwrap()[0].1;
        let Some((0xC0, rooms)) = x.dict_get(cave, b"Room") else { panic!("no rooms") };
        let room = items(&x, rooms).unwrap()[0].1;
        let past = file.len() as u32 + 16;
        let broken = |dict: u32, key: &[u8]| {
            let mut f = file.clone();
            set_value(&mut f, dict, key, past);
            map_param(&f, "Cave", &at)
        };
        assert_eq!(broken(root, b"Cave"), Err(ReadError::DocBroken), "the page");
        assert_eq!(broken(cave, b"Facility"), Err(ReadError::DocBroken), "a list of the page");
        assert_eq!(broken(b1, b"TBox"), Err(ReadError::DocBroken), "a floor's list");
        assert_eq!(broken(room, b"Floor"), Err(ReadError::DocBroken), "a value's array");
        assert_eq!(broken(room, b"CenterTrans"), Err(ReadError::DocBroken), "a value's array");
        assert_eq!(broken(room, b"Entrance"), Err(ReadError::DocBroken), "a room's list");
        let mut f = file.clone();
        set_value(&mut f, root, b"Cave", past);
        assert_eq!(has_map_page(&f, "Cave"), Err(ReadError::DocBroken));
        assert_eq!(map_param(&f, "Field", &at).map(|j| j.is_some()), Ok(true), "the other pages read");
        // (a root past the file's end: no pages, not "no such page")
        let mut f = file.clone();
        f[12..16].copy_from_slice(&(file.len() as u32 - 2).to_le_bytes());
        assert_eq!(map_param(&f, "Cave", &at), Err(ReadError::NoMapPages));
        // (a key outside the key table: broken, not a key the entry lacks; the root's and an entry's)
        for (dict, key) in [(root, &b"Cave"[..]), (room, &b"ZoomScale"[..])] {
            let mut f = file.clone();
            let e = entry_of(&f, dict, key);
            f[e..e + 3].copy_from_slice(&[0xFF, 0xFF, 0xFF]);
            assert_eq!(map_param(&f, "Cave", &at), Err(ReadError::DocBroken), "{}", String::from_utf8_lossy(key));
        }
        // (a key inside the file without its end: broken too, not a page or a field the file lacks; the page's own
        //  key, and a field's that starts like a key asked for)
        for key in [&b"Cave"[..], &b"ZoomScale"[..]] {
            let mut f = file.clone();
            let x = Doc::open(&f).unwrap().0;
            let i = (0..x.h.nkeys).find(|&i| x.key(i) == Some(key)).unwrap();
            let (start, span) = x.table_raw(x.h.keys, x.h.nkeys, i).unwrap();
            f[start..start + span].iter_mut().filter(|c| **c == 0).for_each(|c| *c = b'X');
            assert_eq!(map_param(&f, "Cave", &at), Err(ReadError::DocBroken), "{}", String::from_utf8_lossy(key));
            assert_eq!(has_map_page(&f, "Cave"), Err(ReadError::DocBroken));
        }
        // (a value of another type is left out, as before: a bool where a list is)
        let mut root = Dict::new();
        let mut page = Dict::new();
        page.insert("TBox", Node::Bool(true));
        root.insert("Cave", Node::Dict(page));
        assert!(map_param(&doc(Node::Dict(root)), "Cave", &at).unwrap().unwrap().starts_with(r#"{"page":"Cave","#));
    }

    #[test]
    fn a_maps_dungeon_is_its_parameters_dungeon_param_and_the_name_its_target_hashes() {
        let refs = |dungeon: Option<&str>, parent: Option<&str>| {
            let mut d = Dict::new();
            if let Some(n) = dungeon {
                d.insert("DungeonParam", Node::string(&format!("Work/{n}")));
            }
            if let Some(n) = parent {
                d.insert(
                    "$parent",
                    Node::string(&format!("Work/Banc/GameBancParam/{n}.game__banc__GameBancParam.gyml")),
                );
            }
            d.insert("AreaIndex", Node::Int(3));
            doc(Node::Dict(d))
        };
        let param = "Scene/Component/DungeonParam/Cave_Child.game__scene__DungeonParam.gyml";
        assert_eq!(game_banc_links(&refs(Some(param), None)), Ok((Some("Cave_Child".into()), None)));
        assert_eq!(game_banc_links(&refs(None, Some("Cave_Child"))), Ok((None, Some("Cave_Child".into()))));
        assert_eq!(
            game_banc_links(&refs(Some("Other/Cave.game__scene__DungeonParam.gyml"), None)),
            Ok((None, None)),
            "a reference to another folder names no DungeonParam"
        );
        assert_eq!(
            game_banc_links(&refs(Some("Scene/Component/DungeonParam/../x.gyml"), None)),
            Ok((None, None)),
            "nor one that is no name"
        );
        assert_eq!(game_banc_links(b"nope"), Err(ReadError::NotByml));
        let dungeon = |target: Option<Node>, field: bool| {
            let mut d = Dict::new();
            if let Some(t) = target {
                d.insert("TargetGameData", t);
            }
            if field {
                d.insert("IsFieldData", Node::Bool(true));
            }
            doc(Node::Dict(d))
        };
        let hash = |s: &str| Node::UInt(crate::patch::flag_hash(s.as_bytes()));
        let named =
            |n: Option<&str>, field: bool| MapDungeon { param: "Cave_Child".into(), name: n.map(Into::into), field };
        assert_eq!(
            map_dungeon(&dungeon(Some(hash("Cave_Child")), false), "Cave_Child"),
            Ok(named(Some("Cave_Child"), false))
        );
        assert_eq!(
            map_dungeon(&dungeon(Some(hash("Cave")), true), "Cave_Child"),
            Ok(named(Some("Cave"), true)),
            "its name without _Child"
        );
        assert_eq!(map_dungeon(&dungeon(Some(hash("Other")), false), "Cave_Child"), Ok(named(None, false)));
        assert_eq!(map_dungeon(&dungeon(None, true), "Cave_Child"), Ok(named(None, true)));
    }

    #[test]
    fn texts_by_label() {
        let mut m = Msbt::new(Encoding::Utf8);
        m.set("Hi", "Hello {color:highlight}there{/color}", Tags::game()).unwrap();
        let arc = crate::sarc::build(&[("Msg/A.msbt", &m.write().unwrap())]).unwrap();
        let mut t = Texts::new(arc).unwrap();
        assert_eq!(t.text("Msg/A.msbt", "Hi", false).unwrap().as_deref(), Some("Hello there"));
        assert_eq!(t.text("Msg/A.msbt", "Hi", true).unwrap().as_deref(), Some("Hello {color:highlight}there{/color}"));
        assert_eq!(t.text("Msg/A.msbt", "No", false).unwrap(), None);
        assert_eq!(t.text("Msg/B.msbt", "Hi", false).unwrap(), None);
        assert_eq!(Texts::new(b"nope".to_vec()).unwrap_err(), ReadError::NotSarc);
    }

    #[test]
    fn plain_leaves_tags_out() {
        assert_eq!(
            plain(&[b'a', 0x0E, 0, 0, 3, 0, 1, 0, 9, b'b', 0x0F, 0, 0, 3, 0, b'c', 0, b'd'], Encoding::Utf8),
            "abc"
        );
        let utf16 = [b'a', 0, 0x0E, 0, 1, 0, 2, 0, 2, 0, 7, 7, b'b', 0, 0, 0];
        assert_eq!(plain(&utf16, Encoding::Utf16), "ab");
    }

    #[test]
    fn names_and_codes() {
        assert_eq!(archive_code("USen"), Some("USen"));
        assert_eq!(archive_code("usen"), None, "a code is exact");
        assert_eq!(archive_code("EN-gb"), Some("EUen"));
        assert_eq!(archive_code("es-419"), Some("USes"));
        assert_eq!(archive_code("xx"), None);
        assert!(name_ok("ActorInfo", NameKind::Table));
        assert!(!name_ok("Actor_Info", NameKind::Table));
        assert!(name_ok("ActorMsg/PouchContent.msbt", NameKind::MessageFile));
        assert!(!name_ok("a//b", NameKind::MessageFile));
        assert!(!name_ok("../b", NameKind::MessageFile));
        assert!(!name_ok("a/.", NameKind::MessageFile));
        assert!(name_ok("a/...", NameKind::MessageFile));
    }
}
