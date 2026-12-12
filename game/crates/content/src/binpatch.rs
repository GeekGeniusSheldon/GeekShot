//! Asset patches (`.lspatch`): a game file changed by a mod, shipped as the author's changes to the game's own file
//! rather than the whole file. A mod's `romfs/<game path>.lspatch` makes the file served at `<game path>`
//! ([`crate::merge`] applies it); `mod asset` makes one from an edited copy. docs/modding/files.md is the author's
//! guide.
//!
//! **What is diffed.** The plain bytes: a `.zs` file's decompressed content, so a small edit is a small patch whatever
//! the compressor did with the rest. The caller decodes the game's file before [`make`] and [`apply`], and writes the
//! result as the layers serve it (a `.zs` as a zstd frame).
//!
//! **The format.** A head of [`HEAD`] bytes, little-endian: the magic `LSPATCH\0`, the version ([`VERSION`]), the
//! original's length and the result's, the SHA-256 of each, and the body's length; then the body, one zstd frame. The
//! body holds two streams: the ops (a varint of their bytes, then each op as three varints: bytes added, bytes copied,
//! and, when it copies, where from as a zigzag step from the end of the last copy) and after them the added bytes, in
//! the ops' order. A copy is from the original; the ops rebuild the result front to back.
//!
//! **The algorithm** (xdelta's, in short): the original is indexed by a hash of each aligned block of [`BLOCK`]
//! bytes; the result is scanned with a rolling hash of the same width, and a window whose hash finds a block that
//! holds the same bytes is a match, extended forward and backward as far as the bytes agree. What lies between two
//! matches is added. A one-byte edit costs about its own bytes and a few of op; an insertion is found again
//! [`BLOCK`] bytes after it at most. A hash slot keeps one block (the first): a collision loses a candidate, never
//! correctness. A filter of bits, small enough to stay in the CPU's cache, answers most lookups of a window that
//! matches nothing, the case of a file mostly new.
//!
//! **Untrusted input.** A patch comes from a mod: every length is bounded ([`RESULT_MAX`] for the original and the
//! result, the body's unpacked size by the result's), every copy is checked inside the original and every op must
//! make bytes, the result must be exactly its stated length and hash, and nothing panics. Applied to another
//! original than the one it was made from (a game update), it is refused ([`Error::OtherOriginal`]): the hash of the
//! original is in the head, so a patch never makes a damaged file.

use std::io::Read as _;

use sha2::{Digest, Sha256};

/// The file name's end of an asset patch in a mod's `romfs/`.
pub const EXTENSION: &str = ".lspatch";
/// The head's first bytes.
pub const MAGIC: [u8; 8] = *b"LSPATCH\0";
/// The format's version this writes and reads.
pub const VERSION: u32 = 1;
/// The head's bytes.
pub const HEAD: usize = 8 + 4 + 8 + 8 + 32 + 32 + 8;
/// The largest original or result: the merged-file step's largest read (`merge::PART_MAX`).
pub const RESULT_MAX: usize = 256 << 20;
/// The bytes a block of the original's index spans, and the rolling hash's window.
pub const BLOCK: usize = 16;
/// The largest op stream a result of `n` bytes may have: one byte of ops a byte of result, and 64 more. [`make`]
/// keeps within it (an op it writes makes [`BLOCK`] bytes or more and takes 15 at most; past it, it writes one add).
const fn ops_max(n: usize) -> usize {
    n.saturating_add(64)
}
/// The largest zstd window a body may ask for: a reader holds at most this much of the body at once.
pub const WINDOW_MAX: u64 = 8 << 20;

/// Why a patch could not be made or applied.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum Error {
    /// The bytes do not start with [`MAGIC`].
    #[error("not an asset patch (it does not start with LSPATCH)")]
    NotAPatch,
    /// A version this Longshot does not read.
    #[error("an asset patch of format {0}, which this Longshot does not read (it reads {VERSION}): update Longshot")]
    Version(u32),
    /// Made from another file than the one given: the game's file changed (an update), or another file's patch.
    #[error(
        "made from another version of the game's file ({want_len} bytes, SHA-256 {want}; this game's is {have_len} \
         bytes, {have}): make the patch again from this game's file"
    )]
    OtherOriginal {
        /// The original's length the patch was made from.
        want_len: u64,
        /// Its SHA-256, in hex.
        want: String,
        /// The given original's length.
        have_len: u64,
        /// Its SHA-256, in hex.
        have: String,
    },
    /// A file larger than [`RESULT_MAX`].
    #[error("{0} bytes, more than the {RESULT_MAX} an asset patch takes")]
    TooLarge(u64),
    /// The patch's bytes are not what its head says (damaged, cut short, or made wrong).
    #[error("damaged: {0}")]
    Corrupt(&'static str),
}

/// A patch's head: what it was made from and what it makes.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Head {
    /// The original's length.
    pub original_len: u64,
    /// The result's length.
    pub result_len: u64,
    /// The original's SHA-256.
    pub original_sha: [u8; 32],
    /// The result's SHA-256.
    pub result_sha: [u8; 32],
    /// The body's length (its zstd frame).
    pub body_len: u64,
}

impl Head {
    /// Whether `original` is the file the patch was made from (its length, then its hash).
    #[must_use]
    pub fn fits(&self, original: &[u8]) -> bool {
        self.original_len == original.len() as u64 && self.original_sha == sha256(original)
    }

    /// Whether `result` is the file the patch makes.
    #[must_use]
    pub fn makes(&self, result: &[u8]) -> bool {
        self.result_len == result.len() as u64 && self.result_sha == sha256(result)
    }

    /// `original` checked: [`Error::OtherOriginal`] when it is not the file the patch was made from.
    pub fn check(&self, original: &[u8]) -> Result<(), Error> {
        if self.fits(original) { Ok(()) } else { Err(self.other(original)) }
    }

    /// [`Error::OtherOriginal`] for `original`.
    fn other(&self, original: &[u8]) -> Error {
        Error::OtherOriginal {
            want_len: self.original_len,
            want: hex(&self.original_sha),
            have_len: original.len() as u64,
            have: hex(&sha256(original)),
        }
    }

    fn write(&self, out: &mut Vec<u8>) {
        out.extend_from_slice(&MAGIC);
        out.extend_from_slice(&VERSION.to_le_bytes());
        out.extend_from_slice(&self.original_len.to_le_bytes());
        out.extend_from_slice(&self.result_len.to_le_bytes());
        out.extend_from_slice(&self.original_sha);
        out.extend_from_slice(&self.result_sha);
        out.extend_from_slice(&self.body_len.to_le_bytes());
    }
}

/// The path an asset patch's path patches: `path` without its [`EXTENSION`], in any case, with a name before it in
/// its last part; `None` when it is no asset patch's. The one rule the loader and `mod asset` share.
#[must_use]
pub fn target_of(path: &str) -> Option<&str> {
    let n = EXTENSION.len();
    let leaf = path.rsplit('/').next().unwrap_or(path);
    (leaf.len() > n && leaf.as_bytes()[leaf.len() - n..].eq_ignore_ascii_case(EXTENSION.as_bytes()))
        .then(|| &path[..path.len() - n])
}

/// SHA-256 of `data`.
#[must_use]
pub fn sha256(data: &[u8]) -> [u8; 32] {
    Sha256::digest(data).into()
}

/// Bytes in lower-case hex.
#[must_use]
pub fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// A patch's head read and checked (magic, version, lengths within [`RESULT_MAX`], the body's length the rest of the
/// bytes). The body is not read.
pub fn head(patch: &[u8]) -> Result<Head, Error> {
    if patch.len() < MAGIC.len() || patch[..MAGIC.len()] != MAGIC {
        return Err(Error::NotAPatch);
    }
    if patch.len() < HEAD {
        return Err(Error::Corrupt("its head is cut short"));
    }
    let u64_at = |at: usize| {
        let mut b = [0; 8];
        b.copy_from_slice(&patch[at..at + 8]);
        u64::from_le_bytes(b)
    };
    let mut v = [0; 4];
    v.copy_from_slice(&patch[8..12]);
    let version = u32::from_le_bytes(v);
    if version != VERSION {
        return Err(Error::Version(version));
    }
    let sha_at = |at: usize| {
        let mut b = [0; 32];
        b.copy_from_slice(&patch[at..at + 32]);
        b
    };
    let h = Head {
        original_len: u64_at(12),
        result_len: u64_at(20),
        original_sha: sha_at(28),
        result_sha: sha_at(60),
        body_len: u64_at(92),
    };
    for n in [h.original_len, h.result_len] {
        if n > RESULT_MAX as u64 {
            return Err(Error::TooLarge(n));
        }
    }
    if h.body_len != (patch.len() - HEAD) as u64 {
        return Err(Error::Corrupt("its body is not the length its head says"));
    }
    Ok(h)
}

/// The patch that makes `result` of `original`.
pub fn make(original: &[u8], result: &[u8]) -> Result<Vec<u8>, Error> {
    for d in [original, result] {
        if d.len() > RESULT_MAX {
            return Err(Error::TooLarge(d.len() as u64));
        }
    }
    let mut ops = Vec::new();
    let mut added = Vec::new();
    diff(original, result, &mut ops, &mut added);
    if ops.len() > ops_max(result.len()) {
        // (never for a real file: the whole result added, which every reader takes)
        (ops, added) = (Vec::new(), result.to_vec());
        varint(&mut ops, result.len() as u64);
        varint(&mut ops, 0);
    }
    let mut body = Vec::with_capacity(ops.len() + added.len() + 10);
    varint(&mut body, ops.len() as u64);
    body.extend_from_slice(&ops);
    body.extend_from_slice(&added);
    let frame = ruzstd::encoding::compress_to_vec(body.as_slice(), ruzstd::encoding::CompressionLevel::Fastest);
    let h = Head {
        original_len: original.len() as u64,
        result_len: result.len() as u64,
        original_sha: sha256(original),
        result_sha: sha256(result),
        body_len: frame.len() as u64,
    };
    let mut out = Vec::with_capacity(HEAD + frame.len());
    h.write(&mut out);
    out.extend_from_slice(&frame);
    Ok(out)
}

/// `original` patched: the result, checked against the head's length and hash.
pub fn apply(original: &[u8], patch: &[u8]) -> Result<Vec<u8>, Error> {
    let h = head(patch)?;
    if !h.fits(original) {
        return Err(h.other(original));
    }
    // (lengths within RESULT_MAX, checked by head)
    let result_len = h.result_len as usize;
    let mut frame = &patch[HEAD..];
    frame_window(frame)?;
    let mut dec =
        ruzstd::decoding::StreamingDecoder::new(&mut frame).map_err(|_| Error::Corrupt("its body is not zstd"))?;
    // (read as it is needed, never whole: the ops, bounded by the result's length, then each add's bytes straight
    // into the result. What is held is the result, the ops and the decoder's window, whatever the frame inflates to)
    let ops_len = usize::try_from(read_varint(&mut dec)?).map_err(|_| Error::Corrupt("its ops' length"))?;
    if ops_len > ops_max(result_len) {
        return Err(Error::Corrupt("its ops are longer than its result can need"));
    }
    let mut ops_bytes = vec![0; ops_len];
    dec.read_exact(&mut ops_bytes).map_err(|_| Error::Corrupt("its ops are cut short"))?;
    let mut ops = Reader { data: &ops_bytes, at: 0 };
    // (no more reserved than the bytes in hand can make: the original copied and the body)
    let mut out = Vec::with_capacity(result_len.min(original.len().saturating_add(patch.len()).saturating_mul(2)));
    let mut last_end: u64 = 0;
    while ops.at < ops_len {
        let add = usize::try_from(ops.varint()?).map_err(|_| Error::Corrupt("an add's length"))?;
        let copy = usize::try_from(ops.varint()?).map_err(|_| Error::Corrupt("a copy's length"))?;
        if add == 0 && copy == 0 {
            return Err(Error::Corrupt("an op that makes nothing"));
        }
        if add > result_len - out.len() {
            return Err(Error::Corrupt("an add past the result's end"));
        }
        let at = out.len();
        out.resize(at + add, 0);
        dec.read_exact(&mut out[at..]).map_err(|_| Error::Corrupt("an add past the added bytes' end"))?;
        if copy > 0 {
            let step = unzigzag(ops.varint()?);
            let from = i128::from(last_end) + i128::from(step);
            let from = u64::try_from(from).map_err(|_| Error::Corrupt("a copy before the original's start"))?;
            let end = from.checked_add(copy as u64).ok_or(Error::Corrupt("a copy's end"))?;
            if end > original.len() as u64 || copy > result_len - out.len() {
                return Err(Error::Corrupt("a copy past the original's end or the result's"));
            }
            out.extend_from_slice(&original[from as usize..end as usize]);
            last_end = end;
        }
    }
    let mut more = [0u8; 1];
    match dec.read(&mut more) {
        Ok(0) => {}
        Ok(_) => return Err(Error::Corrupt("added bytes no op uses")),
        Err(_) => return Err(Error::Corrupt("its body cannot be decompressed")),
    }
    drop(dec);
    if !frame.is_empty() {
        return Err(Error::Corrupt("bytes after its body's zstd frame"));
    }
    if !h.makes(&out) {
        return Err(Error::Corrupt("its result is not the file its head names"));
    }
    Ok(out)
}

/// The window a body's zstd frame asks its decoder to keep: refused past [`WINDOW_MAX`], and a frame that is not one
/// zstd frame of the plain kind (a skippable frame, a dictionary) refused too.
fn frame_window(frame: &[u8]) -> Result<u64, Error> {
    if frame.len() < 6 || frame[..4] != [0x28, 0xB5, 0x2F, 0xFD] {
        return Err(Error::Corrupt("its body is not a zstd frame"));
    }
    let fhd = frame[4];
    if fhd & 3 != 0 {
        return Err(Error::Corrupt("its body's frame names a dictionary"));
    }
    let window = if fhd & 0x20 != 0 {
        // (single segment: the window is the content's size, which follows)
        let n = [1usize, 2, 4, 8][usize::from(fhd >> 6)];
        let b = frame.get(5..5 + n).ok_or(Error::Corrupt("its body's frame head is cut short"))?;
        let mut v = b.iter().rev().fold(0u64, |v, &x| (v << 8) | u64::from(x));
        if n == 2 {
            v += 256;
        }
        v
    } else {
        let d = frame[5];
        let base = 1u64 << (10 + (d >> 3));
        base + (base / 8) * u64::from(d & 7)
    };
    if window > WINDOW_MAX {
        return Err(Error::Corrupt("its body's zstd window is larger than 8 MiB"));
    }
    Ok(window)
}

/// A varint read from a stream.
fn read_varint(r: &mut impl std::io::Read) -> Result<u64, Error> {
    let mut v: u64 = 0;
    for shift in (0..64).step_by(7) {
        let mut b = [0u8; 1];
        r.read_exact(&mut b).map_err(|_| Error::Corrupt("its body is cut short"))?;
        let part = u64::from(b[0] & 0x7f);
        if shift == 63 && part > 1 {
            return Err(Error::Corrupt("a number too large"));
        }
        v |= part << shift;
        if b[0] & 0x80 == 0 {
            return Ok(v);
        }
    }
    Err(Error::Corrupt("a number too long"))
}

/// Reads varints from a body.
struct Reader<'a> {
    data: &'a [u8],
    at: usize,
}

impl Reader<'_> {
    fn varint(&mut self) -> Result<u64, Error> {
        let mut v: u64 = 0;
        for shift in (0..64).step_by(7) {
            let b = *self.data.get(self.at).ok_or(Error::Corrupt("an op is cut short"))?;
            self.at += 1;
            let part = u64::from(b & 0x7f);
            if shift == 63 && part > 1 {
                return Err(Error::Corrupt("a number too large"));
            }
            v |= part << shift;
            if b & 0x80 == 0 {
                return Ok(v);
            }
        }
        Err(Error::Corrupt("a number too long"))
    }
}

fn varint(out: &mut Vec<u8>, mut v: u64) {
    while v >= 0x80 {
        out.push((v as u8 & 0x7f) | 0x80);
        v >>= 7;
    }
    out.push(v as u8);
}

fn zigzag(v: i64) -> u64 {
    ((v << 1) ^ (v >> 63)) as u64
}

fn unzigzag(v: u64) -> i64 {
    ((v >> 1) as i64) ^ -((v & 1) as i64)
}

/// The rolling hash's base (odd), and its power for the byte leaving the window.
const BASE: u64 = 0x0100_0000_01b3;
const BASE_OUT: u64 = {
    let mut p = 1u64;
    let mut i = 1;
    while i < BLOCK {
        p = p.wrapping_mul(BASE);
        i += 1;
    }
    p
};

/// The polynomial hash of a window of [`BLOCK`] bytes.
fn hash(w: &[u8]) -> u64 {
    w.iter().fold(0u64, |h, &b| h.wrapping_mul(BASE).wrapping_add(u64::from(b) + 1))
}

/// The hash moved one byte on: `out` leaves the window, `inn` enters it.
fn roll(h: u64, out: u8, inn: u8) -> u64 {
    h.wrapping_sub((u64::from(out) + 1).wrapping_mul(BASE_OUT)).wrapping_mul(BASE).wrapping_add(u64::from(inn) + 1)
}

/// A hash's well-mixed top bits.
fn mixed(h: u64) -> u64 {
    (h ^ (h >> 31)).wrapping_mul(0x9e37_79b9_7f4a_7c15)
}

/// The bytes `a` and `b` share from their starts.
fn common_prefix(a: &[u8], b: &[u8]) -> usize {
    let n = a.len().min(b.len());
    let mut i = 0;
    while i + 8 <= n {
        let x = u64::from_le_bytes(a[i..i + 8].try_into().unwrap_or_default());
        let y = u64::from_le_bytes(b[i..i + 8].try_into().unwrap_or_default());
        if x != y {
            return i + ((x ^ y).trailing_zeros() / 8) as usize;
        }
        i += 8;
    }
    while i < n && a[i] == b[i] {
        i += 1;
    }
    i
}

/// The bytes `a` and `b` share from their ends.
fn common_suffix(a: &[u8], b: &[u8]) -> usize {
    a.iter().rev().zip(b.iter().rev()).take_while(|(x, y)| x == y).count()
}

/// The original's index: each aligned block by its hash, and a filter of bits that says which hashes are not there.
struct Index {
    slots: Vec<u32>,
    shift: u32,
    filter: Vec<u64>,
    filter_shift: u32,
}

impl Index {
    const EMPTY: u32 = u32::MAX;

    fn new(original: &[u8]) -> Index {
        let blocks = original.len() / BLOCK;
        let bits = (blocks.max(1) * 2).next_power_of_two().trailing_zeros().max(10);
        // (8 bits a block: a window that matches nothing is told so by the filter 7 times in 8, from a few MB)
        let filter_bits = (blocks.max(1) * 8).next_power_of_two().trailing_zeros().max(12);
        let mut ix = Index {
            slots: vec![Self::EMPTY; 1 << bits],
            shift: 64 - bits,
            filter: vec![0; 1 << (filter_bits - 6)],
            filter_shift: 64 - filter_bits,
        };
        // (backward, so the first block of equal ones keeps the slot)
        for i in (0..blocks).rev() {
            let m = mixed(hash(&original[i * BLOCK..(i + 1) * BLOCK]));
            ix.slots[(m >> ix.shift) as usize] = i as u32;
            let f = (m.rotate_left(32) >> ix.filter_shift) as usize;
            ix.filter[f >> 6] |= 1 << (f & 63);
        }
        ix
    }

    /// The block a window's hash may be, `None` when none is.
    fn find(&self, h: u64) -> Option<usize> {
        let m = mixed(h);
        let f = (m.rotate_left(32) >> self.filter_shift) as usize;
        if self.filter[f >> 6] & (1 << (f & 63)) == 0 {
            return None;
        }
        let s = self.slots[(m >> self.shift) as usize];
        (s != Self::EMPTY).then_some(s as usize)
    }
}

/// The ops and added bytes that make `result` of `original`.
fn diff(original: &[u8], result: &[u8], ops: &mut Vec<u8>, added: &mut Vec<u8>) {
    let mut emit = |pending: &[u8], copy: Option<(usize, usize)>, last_end: &mut u64| {
        varint(ops, pending.len() as u64);
        added.extend_from_slice(pending);
        match copy {
            Some((from, len)) => {
                varint(ops, len as u64);
                varint(ops, zigzag(from as i64 - *last_end as i64));
                *last_end = (from + len) as u64;
            }
            None => varint(ops, 0),
        }
    };
    let mut last_end = 0u64;
    let (rlen, olen) = (result.len(), original.len());
    let mut pending = 0;
    let mut pos = 0;
    // (the common case first: the start agrees, and often the end)
    let head = common_prefix(original, result);
    if head >= BLOCK {
        emit(&[], Some((0, head)), &mut last_end);
        pos = head;
        pending = head;
    }
    if olen >= BLOCK && rlen >= BLOCK {
        let ix = Index::new(original);
        let mut h = if pos + BLOCK <= rlen { hash(&result[pos..pos + BLOCK]) } else { 0 };
        while pos + BLOCK <= rlen {
            if let Some(block) = ix.find(h) {
                let s = block * BLOCK;
                if original[s..s + BLOCK] == result[pos..pos + BLOCK] {
                    let back = common_suffix(&original[..s], &result[pending..pos]);
                    let fwd = BLOCK + common_prefix(&original[s + BLOCK..], &result[pos + BLOCK..]);
                    let (t0, s0) = (pos - back, s - back);
                    emit(&result[pending..t0], Some((s0, back + fwd)), &mut last_end);
                    pos = t0 + back + fwd;
                    pending = pos;
                    if pos + BLOCK <= rlen {
                        h = hash(&result[pos..pos + BLOCK]);
                    }
                    continue;
                }
            }
            if pos + BLOCK < rlen {
                h = roll(h, result[pos], result[pos + BLOCK]);
            }
            pos += 1;
        }
    }
    if pending < rlen {
        emit(&result[pending..], None, &mut last_end);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Made-up bytes: a xorshift's, from `seed`.
    fn noise(n: usize, seed: u64) -> Vec<u8> {
        let mut x = seed | 1;
        (0..n)
            .map(|_| {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                x as u8
            })
            .collect()
    }

    /// Made-up bytes with structure: records of a few fields, as the game's tables have.
    fn records(n: usize) -> Vec<u8> {
        let mut out = Vec::with_capacity(n);
        let mut i: u32 = 0;
        while out.len() < n {
            out.extend_from_slice(b"Row");
            out.extend_from_slice(&i.to_le_bytes());
            out.extend_from_slice(&(i.wrapping_mul(2_654_435_761)).to_le_bytes());
            out.extend_from_slice(&[0, 0, 0x80, 0x3f]);
            i += 1;
        }
        out.truncate(n);
        out
    }

    fn round(original: &[u8], result: &[u8]) -> Vec<u8> {
        let p = make(original, result).unwrap();
        assert_eq!(apply(original, &p).unwrap(), result);
        p
    }

    #[test]
    fn a_patchs_target_in_any_case() {
        assert_eq!(target_of("UI/a.zs.lspatch"), Some("UI/a.zs"));
        assert_eq!(target_of("UI/a.zs.LsPatch"), Some("UI/a.zs"));
        assert_eq!(target_of("UI/.lspatch"), None);
        assert_eq!(target_of("UI/a.zs"), None);
    }

    #[test]
    fn round_trips() {
        let o = noise(100_000, 1);
        round(&o, &o);
        round(&o, &[]);
        round(&[], &o);
        round(&[], &[]);
        round(b"short", b"shorter");
        let mut r = o.clone();
        r[500] ^= 1;
        r.splice(40_000..40_000, b"inserted bytes".iter().copied());
        r.drain(70_000..70_100);
        r.extend_from_slice(&o[1000..9000]);
        round(&o, &r);
        // (moved blocks, an entirely new file)
        let mut moved = o[50_000..].to_vec();
        moved.extend_from_slice(&o[..50_000]);
        round(&o, &moved);
        round(&o, &noise(80_000, 9));
    }

    #[test]
    fn a_small_edit_is_a_small_patch() {
        let o = records(1 << 20);
        let mut r = o.clone();
        r[300_000..300_004].copy_from_slice(&7u32.to_le_bytes());
        r[900_001] = b'X';
        let p = round(&o, &r);
        assert!(p.len() < HEAD + 100, "{} bytes", p.len());
        let mut ins = o.clone();
        ins.splice(500_000..500_000, b"a new row".iter().copied());
        let p = round(&o, &ins);
        assert!(p.len() < HEAD + 100, "{} bytes", p.len());
        // (the same file: the head and a frame of one op)
        assert!(round(&o, &o).len() < HEAD + 40);
    }

    #[test]
    fn another_original_is_refused() {
        let o = noise(10_000, 3);
        let mut r = o.clone();
        r[10] = 0;
        let p = make(&o, &r).unwrap();
        let mut other = o.clone();
        other[9999] ^= 0xff;
        let e = apply(&other, &p).unwrap_err();
        assert!(matches!(e, Error::OtherOriginal { want_len: 10_000, have_len: 10_000, .. }), "{e}");
        assert!(e.to_string().contains("another version of the game's file"));
        assert!(matches!(apply(&o[..9000], &p), Err(Error::OtherOriginal { .. })));
        let h = head(&p).unwrap();
        assert!(h.fits(&o) && !h.fits(&other) && h.makes(&r));
    }

    #[test]
    fn damaged_patches_are_refused_not_panicked_on() {
        let o = records(50_000);
        let mut r = o.clone();
        r[1234] = 1;
        r.extend_from_slice(b"tail");
        let p = make(&o, &r).unwrap();
        assert_eq!(apply(&o, b"nope"), Err(Error::NotAPatch));
        let mut v = p.clone();
        v[8] = 2;
        assert_eq!(apply(&o, &v), Err(Error::Version(2)));
        let mut big = p.clone();
        big[20..28].copy_from_slice(&u64::MAX.to_le_bytes());
        assert!(matches!(apply(&o, &big), Err(Error::TooLarge(_))));
        // (every cut, and every byte flipped: an error or, where the flip is in no byte read, the same result)
        for n in 0..p.len() {
            assert!(apply(&o, &p[..n]).is_err(), "cut at {n}");
        }
        for i in 0..p.len() {
            for bit in [0x01, 0x80] {
                let mut d = p.clone();
                d[i] ^= bit;
                if let Ok(out) = apply(&o, &d) {
                    assert_eq!(out, r, "flip at {i}");
                }
            }
        }
        // (random bytes behind a good head)
        for seed in 0..200 {
            let mut d = p[..HEAD].to_vec();
            let body = noise((seed as usize * 37) % 600, seed + 11);
            d[92..100].copy_from_slice(&(body.len() as u64).to_le_bytes());
            d.extend_from_slice(&body);
            assert!(apply(&o, &d).is_err());
            assert!(apply(&o, &noise(seed as usize * 13, seed)).is_err());
        }
    }

    #[test]
    fn crafted_bodies_are_refused() {
        let o = noise(1000, 5);
        // (a body of ops given by hand under a head that names `result`)
        let craft = |body: &[u8], result: &[u8]| {
            let frame = ruzstd::encoding::compress_to_vec(body, ruzstd::encoding::CompressionLevel::Fastest);
            let h = Head {
                original_len: o.len() as u64,
                result_len: result.len() as u64,
                original_sha: sha256(&o),
                result_sha: sha256(result),
                body_len: frame.len() as u64,
            };
            let mut p = Vec::new();
            h.write(&mut p);
            p.extend_from_slice(&frame);
            apply(&o, &p)
        };
        let ops = |v: &[u64]| {
            let mut ops = Vec::new();
            for &x in v {
                varint(&mut ops, x);
            }
            let mut b = Vec::new();
            varint(&mut b, ops.len() as u64);
            b.extend_from_slice(&ops);
            b
        };
        // (a copy past the original's end, before its start, an op of nothing, an add with no bytes)
        assert!(craft(&ops(&[0, 10, zigzag(995)]), &[0; 10]).is_err());
        assert!(craft(&ops(&[0, 10, zigzag(-1)]), &[0; 10]).is_err());
        assert!(craft(&ops(&[0, 0]), &[]).is_err());
        assert!(craft(&ops(&[5, 0]), &[0; 5]).is_err());
        // (a good one, to show the crafting is right)
        assert_eq!(craft(&ops(&[0, 10, zigzag(990)]), &o[990..]).unwrap(), &o[990..]);
        // (a body far larger than the result needs: a zstd bomb)
        let mut bomb = ops(&[1, 0]);
        bomb.extend(std::iter::repeat_n(7u8, 1 << 20));
        assert!(craft(&bomb, &[7]).is_err());
        // (ops longer than the result can need are refused before they are read)
        let mut long = Vec::new();
        varint(&mut long, 1 << 20);
        assert!(craft(&long, &[7]).is_err());
    }

    #[test]
    fn a_large_window_and_bytes_after_the_frame_are_refused() {
        let o = noise(5000, 2);
        let mut r = o.clone();
        r[7] ^= 1;
        let p = make(&o, &r).unwrap();
        assert!(frame_window(&p[HEAD..]).unwrap() <= WINDOW_MAX);
        // (a window descriptor of 1 GiB)
        let mut big = p.clone();
        assert_eq!(big[HEAD + 4] & 0x20, 0, "not single segment");
        big[HEAD + 5] = 20 << 3;
        assert!(matches!(apply(&o, &big), Err(Error::Corrupt(_))));
        // (a byte after the frame, the head's length made to fit)
        let mut trailing = p.clone();
        trailing.push(0);
        let n = (trailing.len() - HEAD) as u64;
        trailing[92..100].copy_from_slice(&n.to_le_bytes());
        assert_eq!(apply(&o, &trailing), Err(Error::Corrupt("bytes after its body's zstd frame")));
    }

    /// Sizes and times of a 50 MiB file: a local edit, then a file mostly new. Printed (`--nocapture`); the bounds are
    /// loose, for a debug build on a slow PC, and the release numbers are what the docs quote.
    #[test]
    fn sizes_and_speed() {
        let n = if cfg!(debug_assertions) { 8 << 20 } else { 50 << 20 };
        let o = records(n);
        let mut r = o.clone();
        for at in [n / 7, n / 3, n / 2 + 5, n - 100] {
            r[at] ^= 0x55;
        }
        r.splice(n / 4..n / 4, b"inserted".iter().copied());
        let t = std::time::Instant::now();
        let p = make(&o, &r).unwrap();
        let made = t.elapsed();
        let t = std::time::Instant::now();
        assert_eq!(apply(&o, &p).unwrap(), r);
        let applied = t.elapsed();
        eprintln!("{} MiB, local edits: patch {} bytes, make {made:?}, apply {applied:?}", n >> 20, p.len());
        assert!(p.len() < HEAD + 200);
        let fresh = noise(n, 77);
        let t = std::time::Instant::now();
        let p = make(&o, &fresh).unwrap();
        let made = t.elapsed();
        let t = std::time::Instant::now();
        assert_eq!(apply(&o, &p).unwrap(), fresh);
        eprintln!("{} MiB, all new: patch {} bytes, make {made:?}, apply {:?}", n >> 20, p.len(), t.elapsed());
        if !cfg!(debug_assertions) {
            assert!(made.as_secs_f64() < 10.0);
        }
    }

    /// The test vectors other implementations check themselves against (docs/modding/lspatch.md#test-vectors): made-up
    /// files, the patches this code makes of them, and patches every reader must refuse, in hex.
    const VECTORS: &str = "vectors/lspatch.json";

    fn hexed(b: &[u8]) -> serde_json::Value {
        hex(b).into()
    }

    fn vectors() -> serde_json::Value {
        let small: Vec<u8> = (0u8..=255).cycle().take(1000).collect();
        let mut edited = small.clone();
        edited[100..104].copy_from_slice(b"EDIT");
        edited.splice(600..600, b"new".iter().copied());
        edited.truncate(900);
        let good: Vec<(&str, Vec<u8>, Vec<u8>)> = vec![
            ("the same file", small.clone(), small.clone()),
            ("an edit, an insertion and a cut", small.clone(), edited.clone()),
            ("from nothing", Vec::new(), b"all of it added".to_vec()),
            ("to nothing", small.clone(), Vec::new()),
            ("a short file", b"hello".to_vec(), b"jello".to_vec()),
        ];
        let good: Vec<serde_json::Value> = good
            .iter()
            .map(|(name, o, r)| {
                let p = make(o, r).unwrap();
                serde_json::json!({"name": name, "original": hexed(o), "result": hexed(r), "patch": hexed(&p)})
            })
            .collect();
        let p = make(&small, &edited).unwrap();
        let mut other = small.clone();
        other[0] = 1;
        let mut version = p.clone();
        version[8] = 2;
        let mut trailing = p.clone();
        trailing.push(0);
        let n = (trailing.len() - HEAD) as u64;
        trailing[92..100].copy_from_slice(&n.to_le_bytes());
        let mut flipped_sha = p.clone();
        flipped_sha[60] ^= 1;
        let bad: Vec<(&str, Vec<u8>, Vec<u8>, &str)> = vec![
            ("another original", other, p.clone(), "other_original"),
            ("not a patch", small.clone(), b"PATCH not this".to_vec(), "not_a_patch"),
            ("a version this reader does not know", small.clone(), version, "version"),
            ("cut short", small.clone(), p[..p.len() - 1].to_vec(), "corrupt"),
            ("the result's hash is not the result's", small.clone(), flipped_sha, "corrupt"),
            ("a byte after the body's zstd frame", small.clone(), trailing, "corrupt"),
        ];
        let bad: Vec<serde_json::Value> = bad
            .iter()
            .map(|(name, o, p, e)| serde_json::json!({"name": name, "original": hexed(o), "patch": hexed(p), "error": e}))
            .collect();
        serde_json::json!({
            "source": "game/crates/content/src/binpatch.rs (the_vectors_are_current); LONGSHOT_WRITE_VECTORS=1 \
                cargo test -p content the_vectors writes this file again",
            "format": VERSION,
            "apply": good,
            "refuse": bad,
        })
    }

    #[test]
    fn the_vectors_are_current() {
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join(VECTORS);
        let want = vectors();
        if std::env::var_os("LONGSHOT_WRITE_VECTORS").is_some_and(|v| v == "1") {
            let mut text = serde_json::to_string_pretty(&want).unwrap();
            text.push('\n');
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(&path, text).unwrap();
            return;
        }
        let have: serde_json::Value =
            std::fs::read(&path).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or(serde_json::Value::Null);
        assert!(
            have == want,
            "game/crates/content/{VECTORS} is stale: LONGSHOT_WRITE_VECTORS=1 cargo test -p content the_vectors"
        );
        // (and the file read back as another implementation would: each patch applies, each bad one is refused)
        let unhex = |v: &serde_json::Value| -> Vec<u8> {
            let s = v.as_str().unwrap();
            (0..s.len()).step_by(2).map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap()).collect()
        };
        for c in have["apply"].as_array().unwrap() {
            assert_eq!(
                apply(&unhex(&c["original"]), &unhex(&c["patch"])).unwrap(),
                unhex(&c["result"]),
                "{}",
                c["name"]
            );
        }
        for c in have["refuse"].as_array().unwrap() {
            let e = apply(&unhex(&c["original"]), &unhex(&c["patch"])).unwrap_err();
            let kind = match e {
                Error::NotAPatch => "not_a_patch",
                Error::Version(_) => "version",
                Error::OtherOriginal { .. } => "other_original",
                Error::TooLarge(_) => "too_large",
                Error::Corrupt(_) => "corrupt",
            };
            assert_eq!(kind, c["error"], "{}", c["name"]);
        }
    }
}
