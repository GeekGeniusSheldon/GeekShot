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

use std::fmt::Write as _;

use crate::bin::utf8_at;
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

impl ReadError {
    /// A stable code for the kind of error, which never changes meaning.
    #[must_use]
    pub fn code(&self) -> &'static str {
        match self {
            ReadError::NotByml => "read.not_byml",
            ReadError::Version => "read.version",
            ReadError::Tables => "read.tables",
            ReadError::NotRows => "read.not_rows",
            ReadError::RowsDoNotFit => "read.rows_do_not_fit",
            ReadError::RowTooLarge => "read.row_too_large",
            ReadError::RowBroken => "read.row_broken",
            ReadError::NoContainer => "read.no_container",
            ReadError::DocTooLarge { .. } => "read.doc_too_large",
            ReadError::DocBroken => "read.doc_broken",
            ReadError::NoActors => "read.no_actors",
            ReadError::ActorsBroken => "read.actors_broken",
            ReadError::PlacementBroken => "read.placement_broken",
            ReadError::PlacementTooLarge => "read.placement_too_large",
            ReadError::PlacementsTooLarge => "read.placements_too_large",
            ReadError::NoMapList => "read.no_map_list",
            ReadError::NotSarc => "read.not_sarc",
            ReadError::ArchiveBroken => "read.archive_broken",
            ReadError::Msbt(e) => e.code(),
        }
    }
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
        if d.len() < 16 || !(d.starts_with(b"BY") || d.starts_with(b"YB")) {
            return Err(ReadError::NotByml);
        }
        let mut x = Doc { d, h: Header { be: d[0] == b'B', keys: 0, strs: 0, nkeys: 0, nstrs: 0 } };
        let version = x.rd(2, 2);
        if !(2..=7).contains(&version) {
            return Err(ReadError::Version);
        }
        let (keys, strs, root) = (x.rd(4, 4), x.rd(8, 4), x.rd(12, 4));
        let nkeys = x.table_count(keys).ok_or(ReadError::Tables)?;
        let nstrs = x.table_count(strs).ok_or(ReadError::Tables)?;
        x.h = Header { keys, strs, nkeys, nstrs, ..x.h };
        Ok((x, root))
    }

    /// `bytes` bytes at `o` in the document's byte order (the caller checked they are inside).
    fn rd(&self, o: usize, bytes: usize) -> u32 {
        (0..bytes).fold(0u32, |v, i| v | u32::from(self.d[o + if self.h.be { bytes - 1 - i } else { i }]) << (8 * i))
    }
    fn rd64(&self, o: usize) -> u64 {
        let (lo, hi) = (u64::from(self.rd(o, 4)), u64::from(self.rd(o + 4, 4)));
        if self.h.be { lo << 32 | hi } else { hi << 32 | lo }
    }
    fn fits(&self, o: usize, len: usize) -> bool {
        o <= self.d.len() && len <= self.d.len() - o
    }

    /// A string table's (type 0xC2) count, `None` when `off` is no table.
    fn table_count(&self, off: u32) -> Option<u32> {
        if off == 0 {
            return Some(0);
        }
        let off = off as usize;
        if !self.fits(off, 4) || self.d[off] != 0xC2 {
            return None;
        }
        let c = self.rd(off + 1, 3);
        self.fits(off + 4, (c as usize + 1) * 4).then_some(c)
    }

    /// Where string `i` of the table at `off` is in the document (its start and length, without its NUL), `None`
    /// when it is not one.
    fn table_span(&self, off: u32, count: u32, i: u32) -> Option<(usize, usize)> {
        if off == 0 || i >= count {
            return None;
        }
        let (off, i) = (off as usize, i as usize);
        let (a, b) = (self.rd(off + 4 + 4 * i, 4) as usize, self.rd(off + 4 + 4 * (i + 1), 4) as usize);
        if a > b || !self.fits(off + a, b - a) {
            return None;
        }
        let z = self.d[off + a..off + b].iter().position(|&c| c == 0)?;
        Some((off + a, z))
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
}

impl Out {
    fn new(limit: usize) -> Out {
        Out { b: String::new(), limit, failed: None }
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
        let q = json_string(s);
        self.put(&q);
    }
}

/// `s` as a JSON string: `"` and `\` escaped, a control character as `\u00xx`, each byte that does not start a UTF-8
/// sequence as the escape `\ufffd` (the C's `put_str`), everything else as it is.
#[must_use]
pub fn json_string(s: &[u8]) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    let mut i = 0;
    while i < s.len() {
        let c = s[i];
        if c == b'"' || c == b'\\' {
            out.push('\\');
            out.push(c as char);
            i += 1;
        } else if c < 0x20 {
            let _ = write!(out, "\\u{c:04x}");
            i += 1;
        } else if let Some((k, cp)) = utf8_at(&s[i..]) {
            out.push(char::from_u32(cp).unwrap_or('\u{FFFD}'));
            i += k;
        } else {
            out.push_str("\\ufffd");
            i += 1;
        }
    }
    out.push('"');
    out
}

/// A number as C's `%.<digits>g` writes it: `digits` significant digits, trailing zeros dropped, the exponent form
/// (`e+05`, at least two digits) when the exponent is below -4 or at least `digits`. `v` is finite.
fn fmt_g(v: f64, digits: usize) -> String {
    let e = format!("{:.*e}", digits - 1, v);
    let (mant, exp) = e.split_once('e').unwrap_or((&e, "0"));
    let x: i32 = exp.parse().unwrap_or(0);
    let trim = |s: &str| -> String {
        if s.contains('.') { s.trim_end_matches('0').trim_end_matches('.').to_owned() } else { s.to_owned() }
    };
    if x < -4 || x >= digits as i32 {
        format!("{}e{}{:02}", trim(mant), if x < 0 { '-' } else { '+' }, x.unsigned_abs())
    } else {
        trim(&format!("{:.*}", (digits as i32 - 1 - x) as usize, v))
    }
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
    let off = off as usize;
    if !x.fits(off, 4 + 4 + 12) || x.d[off] != 0xC0 || x.rd(off + 1, 3) != 3 {
        return None;
    }
    let mut b = String::from("[");
    for i in 0..3 {
        let t = x.d[off + 4 + i];
        let d = number(x, t, x.rd(off + 8 + 4 * i, 4))?;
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
/// has one: a Gossip Stone's is its message's label), "position": [x, y, z], "params": its Dynamic as JSON, {} without
/// one, "links": linked placement ids when there are any}`. An actor without a Gyaml or a Hash, with a Hash of 0, or with a Translate that is not three finite numbers
/// is left out (a [`PlacementQuery::whole`] read fails instead); one without a Translate is at [0, 0, 0]. On an error
/// `json` holds what was made before it.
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
        placement_links(&x, &mut o, a);
        o.put(",\"params\":");
        match dynamic {
            Some((dt, dv)) => node(&x, &mut o, dt, dv, 1),
            None => o.put("{}"),
        }
        o.put("}");
        // (one placement: at most a row's size)
        if part > 0 && o.failed.is_none() && o.b.len() - start > JSON {
            o.failed = Some(Fail::TooLarge);
        }
        *count += 1;
    }
    *json = o.b;
    *next = i as u32;
    match o.failed {
        Some(Fail::Broken) => Err(ReadError::PlacementBroken),
        Some(Fail::TooLarge) if part > 0 => Err(ReadError::PlacementTooLarge),
        Some(Fail::TooLarge) => Err(ReadError::PlacementsTooLarge),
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
/// world) and `Height` (what the picture shows along Z, metres), `IsDungeon` for a dungeon's.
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

/// What the dungeons' maps file (`data`, [`MAP_PARAM_FILE`]'s) says of `map`'s floors, put on `floors` (the floor the
/// file numbers N is the one named `<N + 1>F`, `B<-N>` below 0): each one's height, the placements its map shows and
/// its rooms. A floor the file does not give, or a map it does not name, is left as it is.
pub fn floor_params(data: &[u8], map: &str, floors: &mut [MapFloor]) -> Result<(), ReadError> {
    let (x, root) = Doc::open(data)?;
    let Some((0xC1, d)) = x.dict_get(root, map.as_bytes()) else { return Ok(()) };
    let num = |(t, v): (u8, u32)| number(&x, t, v);
    let lowest = x.dict_get(d, b"MinFloor").and_then(num).unwrap_or(0.0) as i64;
    let floor = |floors: &[MapFloor], n: i64| {
        // (the floors the map screen names, B9 to 9F)
        let name = match n {
            0..=8 => format!("{}F", n + 1),
            -9..=-1 => format!("B{}", -n),
            _ => return None,
        };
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
    /// What it shows along Z (the capture's `Height`), metres: the picture's height.
    pub depth: f64,
    /// A dungeon's (the capture's `IsDungeon`): its pictures are its floors'.
    pub dungeon: bool,
}

impl MapFrame {
    /// As `content.read.mapFrame` gives it, the picture being `w` x `h` pixels: `{"location", "picture", "left",
    /// "right", "top", "bottom", "floors"}`, the world's X at the picture's left and right edges and its Z at the
    /// picture's top and bottom edges (metres; the width shown is `depth * w / h`, the picture's pixels square): a
    /// top-down view, the world's -Z at its top and -X at its left, as the game's map screen shows it. An area's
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
        let sx = self.depth * f64::from(w) / f64::from(h) / 2.0;
        let sz = self.depth / 2.0;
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

/// What `map`'s picture on the map screen shows of the world, from the map screen's files' bytes (`menu`
/// [`MAP_MENU_FILE`]'s, `capture` [`MAP_CAPTURE_FILE`]'s): the first place of the menu whose `BancName` names the map
/// (an `_Alternative` its `ChangeBancInfo` lists: the map it stands for, its name without `_Alternative`), the
/// `TextureName` of the same rank, and the capture of the place's rank in the capture's list (its `CameraPos`'s X and
/// Z, its `Height`, `IsDungeon`: a dungeon's, whose `TextureName` is the stem of its floors' pictures). `None` when no
/// place names the map, its picture's name is empty, or its capture is missing or has no camera or no height.
pub fn map_frame(menu: &[u8], capture: &[u8], map: &str) -> Result<Option<MapFrame>, ReadError> {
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
            found = Some((rank, place, at));
            break;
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
    let (c, captures) = map_list(capture, b"MapCaptureParamArray")?;
    let Some(&(0xC1, cap)) = captures.get(rank) else { return Ok(None) };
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
    Ok(Some(MapFrame {
        location: String::from_utf8_lossy(location).into_owned(),
        picture: String::from_utf8_lossy(picture).into_owned(),
        x,
        z,
        depth,
        dungeon,
    }))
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
        let actors = vec![
            placement("Obj_A", 0x11, Some([1.0, 2.5, -3.0]), Some(dy)),
            placement("Obj_B", 0, None, None),
            placement("Obj_C", 0x22, None, None),
        ];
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
            r#"{"id":"0000000000000011","actor":"Obj_A","layer":"main","file":"Banc/x.bcett.byml.zs","position":[1,2.5,-3],"params":{"Count":3}},{"id":"0000000000000022","actor":"Obj_C","layer":"main","file":"Banc/x.bcett.byml.zs","position":[0,0,0],"params":{}}"#
        );
        // in parts of one byte: one placement each
        let (mut json, mut count, mut next) = (String::new(), 0, 0);
        assert_eq!(placements_part(&data, &q, &mut next, 1, &mut json, &mut count), Ok(PartEnd::More));
        assert_eq!((count, next), (1, 1));
        assert_eq!(placements_part(&data, &q, &mut next, json.len() + 1, &mut json, &mut count), Ok(PartEnd::Done));
        assert_eq!(count, 2);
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
    /// `Cave` (a dungeon), `Hill` (its adult map `Shared`, which a later place names too), `Bare` (no picture) and
    /// `Late` (no capture of its rank).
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
                place("Bare", &["Bare_Child"], &[""], None),
                place("Late", &["Late_Child"], &["Late_Child_00"], None),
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
        assert_eq!((shared.location.as_str(), shared.picture.as_str()), ("Hill", "Hill_Shared_00"), "the first place");
        assert_eq!((shared.x, shared.z, shared.depth), (1.0, 2.0, 30.0));
        let cave =
            MapFrame { location: "Cave".into(), picture: "Cave".into(), x: 0.0, z: 0.0, depth: 50.0, dungeon: true };
        assert_eq!(frame("Cave"), Some(cave), "a dungeon's: its pictures' stem");
        assert_eq!(frame("Bare_Child"), None, "no picture");
        assert_eq!(frame("Late_Child"), None, "no capture of its rank");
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
        // (a dungeon's: its whole's picture, and its floors)
        f.dungeon = true;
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
