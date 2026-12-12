//! SARC, the game's archives (packs, text archives, layout archives): their members read, members put in by path, and
//! one archive made of several mods' copies. Ported from the archive half of `host/restbl.c` (`restbl_sarc_each`,
//! `restbl_sarc_put`, `restbl_sarc_merge`); the size table itself (RESTBL) is not this module's.
//!
//! **The format.** `"SARC"`, u16 header size, u16 byte order mark 0xFEFF, u32 archive size, u32 data offset, u16
//! version, u16 pad; SFAT: `"SFAT"`, u16 header size, u16 node count, u32 hash key, then per node {u32 name hash, u32
//! attributes (bits 24 to 31: flags, nonzero when it has a name; bits 0 to 23: the name's offset in SFNT / 4), u32 data
//! start, u32 data end}, the data offsets relative to the archive's data offset; SFNT: `"SFNT"`, u16 header size, u16
//! pad, then the NUL-terminated names, each padded to 4 bytes. All little-endian: a big-endian archive is not read.
//!
//! **Alignment.** An archive does not say how its members are aligned, and the game reads them where they lie, so a
//! member written again keeps the alignment its own archive gave it: the largest power of two its offset there is a
//! multiple of, counted from the archive's start and from its data's start (the game's tools align the second, and
//! start the data on a multiple of 8 only), between [`ALIGN_MIN`] and [`ALIGN_MAX`]. The data's first member says
//! nothing by its offset from the data's start (0): it keeps what its offset from the archive's start gave it. The
//! written archive's data starts on a multiple of the largest of its members' alignments. What it costs, each of the
//! game's 10,453 archives laid out again by this rule: an actor pack grows by 2.5% (the median; 2.0% of all the packs'
//! bytes), a layout archive by 0.4%, a text archive by 0.1%.

use crate::bin::{put_u16, put_u32, u16_at, u32_at};

/// The least alignment a written member gets.
pub const ALIGN_MIN: u32 = 8;
/// The most alignment a written member gets.
pub const ALIGN_MAX: u32 = 0x2000;

/// Why an archive could not be read, or made.
#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum SarcError {
    /// Not a little-endian SARC archive this reads: a header, table or name outside it, a member outside it, a member
    /// without a name or whose ASCII name's hash is not its own (the merge and the puts need every member named).
    #[error("not a SARC archive this can take")]
    Unreadable,
    /// One of the copies given to [`merge`] is not an archive this can take, or has another hash key than the game's,
    /// or hashes a name above ASCII another way than the game's.
    #[error("copy {copy} is not a SARC archive this can take")]
    CopyUnreadable {
        /// Its place among the copies.
        copy: usize,
    },
    /// The result would be over its limit or larger than what it is made of, or cannot be a SARC archive (over 65,535
    /// members or 4 GiB).
    #[error("the archive would be too large")]
    TooLarge,
    /// Two members of different names have one hash (a mod's name colliding with another): the game finds members by
    /// hash, and could not tell them apart.
    #[error("two members of different names have one hash: the game could not tell them apart")]
    HashClash,
}

impl SarcError {
    /// A stable code for the kind of error, which never changes meaning.
    #[must_use]
    pub fn code(&self) -> &'static str {
        match self {
            SarcError::Unreadable => "sarc.unreadable",
            SarcError::CopyUnreadable { .. } => "sarc.copy_unreadable",
            SarcError::TooLarge => "sarc.too_large",
            SarcError::HashClash => "sarc.hash_clash",
        }
    }
}

/// One named member of an archive.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Member<'a> {
    /// Its path inside the archive, as the archive spells it (without its NUL).
    pub name: &'a [u8],
    /// Its bytes.
    pub data: &'a [u8],
}

impl<'a> Member<'a> {
    /// Its name as text, `None` when it is not UTF-8.
    #[must_use]
    pub fn name_str(&self) -> Option<&'a str> {
        std::str::from_utf8(self.name).ok()
    }
}

/// Where the archive's parts are.
struct Layout {
    nodes: usize,
    count: usize,
    names: usize,
    data: usize,
    key: u32,
    version: u16,
}

fn layout(p: &[u8]) -> Option<Layout> {
    if p.len() < 0x14 || !p.starts_with(b"SARC") || u16_at(p, 6)? != 0xFEFF {
        return None;
    }
    let head = usize::from(u16_at(p, 4)?);
    let data = u32_at(p, 12)? as usize;
    if head + 12 > p.len() || p.get(head..head + 4)? != b"SFAT" || data > p.len() {
        return None;
    }
    let count = usize::from(u16_at(p, head + 6)?);
    let nodes = head + usize::from(u16_at(p, head + 4)?);
    let names = nodes + count * 16;
    if names + 8 > p.len() || &p[names..names + 4] != b"SFNT" || u16_at(p, names + 4)? < 8 {
        return None;
    }
    let names = names + usize::from(u16_at(p, names + 4)?);
    Some(Layout { nodes, count, names, data, key: u32_at(p, head + 8)?, version: u16_at(p, 16)? })
}

/// One node's facts: its name's place, attributes, hash and data, `None` when any lies outside the archive.
struct Raw<'a> {
    hash: u32,
    flags: u32,
    name: Option<&'a [u8]>,
    data: &'a [u8],
    lo: u32,
}

fn raw<'a>(p: &'a [u8], l: &Layout, i: usize) -> Option<Raw<'a>> {
    let e = l.nodes + i * 16;
    let (hash, attr, lo, hi) = (u32_at(p, e)?, u32_at(p, e + 4)?, u32_at(p, e + 8)?, u32_at(p, e + 12)?);
    if attr >> 24 == 0 {
        return Some(Raw { hash, flags: 0, name: None, data: &[], lo });
    }
    let s = l.names + (attr & 0xFF_FFFF) as usize * 4;
    if s >= p.len() || lo > hi || hi as usize > p.len() - l.data {
        return None;
    }
    let name = crate::bin::cstr_at(p, s)?;
    let data = &p[l.data + lo as usize..l.data + hi as usize];
    Some(Raw { hash, flags: attr >> 24, name: Some(name), data, lo })
}

#[cfg(test)]
thread_local! {
    /// The member tables read on this thread ([`members`], [`Names::of`] and the writer's read): what the pack
    /// builder's tests count its lookups by.
    pub(crate) static TABLES_READ: std::cell::Cell<usize> = const { std::cell::Cell::new(0) };
}

/// The archive's named members, in its order (a member without a name is nothing the game looks up by path, and is
/// left out). [`SarcError::Unreadable`] when it is not a SARC archive or a member lies outside it.
pub fn members(p: &[u8]) -> Result<Vec<Member<'_>>, SarcError> {
    #[cfg(test)]
    TABLES_READ.with(|c| c.set(c.get() + 1));
    let l = layout(p).ok_or(SarcError::Unreadable)?;
    let mut out = Vec::with_capacity(l.count);
    for i in 0..l.count {
        let r = raw(p, &l, i).ok_or(SarcError::Unreadable)?;
        if let Some(name) = r.name {
            out.push(Member { name, data: r.data });
        }
    }
    Ok(out)
}

/// The members of `name`, in the archive's order (an archive can hold a name several times).
pub fn find<'a>(p: &'a [u8], name: &[u8]) -> Result<Vec<&'a [u8]>, SarcError> {
    Ok(members(p)?.into_iter().filter(|m| m.name == name).map(|m| m.data).collect())
}

/// The hash of a name by an archive's key, as the game's tools hash it (each byte unsigned).
#[must_use]
pub fn name_hash(name: &[u8], key: u32) -> u32 {
    name.iter().fold(0u32, |h, &c| h.wrapping_mul(key).wrapping_add(u32::from(c)))
}

/// The alignment an offset says a member had (see the module's doc).
fn align_of(offset: u32) -> u32 {
    let mut a = offset.isolate_lowest_one();
    if a == 0 || a > ALIGN_MAX {
        a = ALIGN_MAX;
    }
    a.max(ALIGN_MIN)
}

/// A member as the writer takes it.
#[derive(Clone, Copy)]
struct Node<'a> {
    name: &'a [u8],
    data: &'a [u8],
    hash: u32,
    /// The top byte of the node's attributes, as its archive has it.
    flags: u32,
    align: u32,
    /// Its place among its archive's nodes.
    at: u32,
}

struct Arc<'a> {
    v: Vec<Node<'a>>,
    key: u32,
    version: u16,
}

/// An ASCII name's hash checked (the tools differ over a byte above 0x7F, so such a name is taken as it is).
fn name_checked(s: &[u8], key: u32, hash: u32) -> bool {
    s.iter().any(|&c| c >= 0x80) || name_hash(s, key) == hash
}

/// The archive's nodes sorted by name (one name's in their order); `None` when it is not one the merge can take.
fn arc_read(p: &[u8]) -> Option<Arc<'_>> {
    #[cfg(test)]
    TABLES_READ.with(|c| c.set(c.get() + 1));
    let l = layout(p)?;
    let mut v = Vec::with_capacity(l.count);
    for i in 0..l.count {
        let r = raw(p, &l, i)?;
        let name = r.name?;
        if !name_checked(name, l.key, r.hash) {
            return None;
        }
        let mut align = align_of((l.data + r.lo as usize) as u32);
        // (lo 0, the data's first member: from the archive's start only)
        if r.lo != 0 && align_of(r.lo) > align {
            align = align_of(r.lo);
        }
        v.push(Node { name, data: r.data, hash: r.hash, flags: r.flags, align, at: i as u32 });
    }
    v.sort_by(|x, y| x.name.cmp(y.name).then(x.at.cmp(&y.at)));
    Some(Arc { v, key: l.key, version: l.version })
}

/// An archive read once as [`put`] reads it (`None` from [`Archive::read`] where [`put`] would refuse it as
/// unreadable): its members, its [`Names`], and [`put_read`] from it, with no read of its table again.
pub struct Archive<'a> {
    arc: Arc<'a>,
    /// The archive's length in bytes.
    len: usize,
}

impl<'a> Archive<'a> {
    /// `p` read (`None`: not an archive [`put`] can take).
    #[must_use]
    pub fn read(p: &'a [u8]) -> Option<Archive<'a>> {
        arc_read(p).map(|arc| Archive { arc, len: p.len() })
    }

    /// Its members, in the archive's order.
    #[must_use]
    pub fn members(&self) -> Vec<Member<'a>> {
        let mut v: Vec<&Node<'a>> = self.arc.v.iter().collect();
        v.sort_by_key(|n| n.at);
        v.into_iter().map(|n| Member { name: n.name, data: n.data }).collect()
    }

    /// Its names and hashes, as [`Names::of`] reads them.
    #[must_use]
    pub fn names(&self) -> Names<'a> {
        let mut names: Vec<(&'a [u8], usize)> = Vec::with_capacity(self.arc.v.len());
        // (the nodes sorted by name already)
        for n in &self.arc.v {
            match names.last_mut() {
                Some((last, k)) if *last == n.name => *k += 1,
                _ => names.push((n.name, 1)),
            }
        }
        let mut hashes: Vec<u32> = self.arc.v.iter().map(|n| n.hash).collect();
        hashes.sort_unstable();
        Names { key: self.arc.key, names, hashes }
    }
}

/// The nodes of one name starting at `at`, in their archive's order.
fn group<'n, 'a>(v: &'n [Node<'a>], at: usize) -> &'n [Node<'a>] {
    let end = v[at..].iter().position(|n| n.name != v[at].name).map_or(v.len(), |k| at + k);
    &v[at..end]
}

fn group_same(x: &[Node<'_>], y: &[Node<'_>]) -> bool {
    x.len() == y.len() && x.iter().zip(y).all(|(a, b)| a.data == b.data)
}

/// The archive of `nodes` (sorted here by hash, as the game's tools write them), at most `cap` bytes.
fn arc_write(nodes: &mut [Node<'_>], key: u32, version: u16, cap: u64) -> Result<Vec<u8>, SarcError> {
    if nodes.len() > 0xFFFF {
        return Err(SarcError::TooLarge);
    }
    nodes.sort_by(|x, y| x.hash.cmp(&y.hash).then(x.name.cmp(y.name)).then(x.at.cmp(&y.at)));
    // (one name several times is a group, as the layout archives hold; two names of one hash are not)
    if nodes.windows(2).any(|w| w[0].hash == w[1].hash && w[0].name != w[1].name) {
        return Err(SarcError::HashClash);
    }
    let mut off = Vec::with_capacity(nodes.len());
    let (mut names_len, mut pos, mut align_max) = (0u64, 0u64, ALIGN_MIN);
    for n in nodes.iter() {
        let a = u64::from(n.align);
        names_len += ((n.name.len() + 4) & !3) as u64;
        pos = (pos + a - 1) & !(a - 1);
        if pos > u64::from(u32::MAX) {
            return Err(SarcError::TooLarge);
        }
        off.push(pos as u32);
        pos += n.data.len() as u64;
        align_max = align_max.max(n.align);
    }
    let names_at = 0x14 + 0x0C + nodes.len() as u64 * 16 + 8;
    let am = u64::from(align_max);
    let data = (names_at + names_len + am - 1) & !(am - 1);
    let total = data + pos;
    if names_len / 4 > 0xFF_FFFF || total > u64::from(u32::MAX) || total > cap {
        return Err(SarcError::TooLarge);
    }
    let mut buf = vec![0u8; total as usize];
    buf[..4].copy_from_slice(b"SARC");
    put_u16(&mut buf, 4, 0x14);
    put_u16(&mut buf, 6, 0xFEFF);
    put_u32(&mut buf, 8, total as u32);
    put_u32(&mut buf, 12, data as u32);
    put_u16(&mut buf, 16, version);
    buf[0x14..0x18].copy_from_slice(b"SFAT");
    put_u16(&mut buf, 0x18, 0x0C);
    put_u16(&mut buf, 0x1A, nodes.len() as u16);
    put_u32(&mut buf, 0x1C, key);
    let sfnt = 0x20 + nodes.len() * 16;
    buf[sfnt..sfnt + 4].copy_from_slice(b"SFNT");
    put_u16(&mut buf, sfnt + 4, 8);
    let data = data as usize;
    let mut name_at = 0usize;
    for (i, n) in nodes.iter().enumerate() {
        let e = 0x20 + i * 16;
        put_u32(&mut buf, e, n.hash);
        put_u32(&mut buf, e + 4, n.flags << 24 | (name_at / 4) as u32);
        put_u32(&mut buf, e + 8, off[i]);
        put_u32(&mut buf, e + 12, off[i] + n.data.len() as u32);
        buf[sfnt + 8 + name_at..sfnt + 8 + name_at + n.name.len()].copy_from_slice(n.name);
        name_at += (n.name.len() + 4) & !3;
        let at = data + off[i] as usize;
        buf[at..at + n.data.len()].copy_from_slice(n.data);
    }
    Ok(buf)
}

// ---- members put in by path

/// One member to put into an archive by [`put`].
#[derive(Debug, Clone, Copy)]
pub struct Put<'a> {
    /// The member's path inside the archive.
    pub name: &'a str,
    /// Its new bytes.
    pub data: &'a [u8],
    /// A member the archive lacks is not added ([`PutStatus::Not`]).
    pub only_replace: bool,
}

/// What [`put`] did with one [`Put`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PutStatus {
    /// Nothing: a name the archive holds several times (which one is meant is not known), a new name that is not
    /// printable ASCII with '/' between its parts or whose hash another member's name has, a new one with
    /// `only_replace`, a name put twice (the second), or bytes over 4 GiB.
    Not,
    /// The member the archive had once, replaced (its hash, flags and alignment kept).
    Replaced,
    /// A new member, its name hashed by the archive's key, aligned as the archive's largest of members with the same
    /// extension.
    Added,
    /// The member the archive had, with the same bytes already.
    Same,
}

/// What [`put`] made.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PutOutput {
    /// The archive written again, `None` when no put changes it.
    pub archive: Option<Vec<u8>>,
    /// Each put's status, in the puts' order.
    pub status: Vec<PutStatus>,
}

/// A name a new member may have: printable ASCII (its hash is the same by every tool's rule), '/' between parts, no
/// empty, "." or ".." part, at most 255 bytes.
fn name_ok(s: &str) -> bool {
    let b = s.as_bytes();
    if b.is_empty() || b.len() > 255 || b.iter().any(|&c| !(0x21..=0x7E).contains(&c) || c == b'\\') {
        return false;
    }
    s.split('/').all(|part| !part.is_empty() && part != "." && part != "..")
}

/// An archive's names and hashes, read once: what a new member's name must not meet for [`put`] to add it.
pub struct Names<'a> {
    key: u32,
    /// Each name and how many members have it, by name.
    names: Vec<(&'a [u8], usize)>,
    /// Every member's hash as the archive has it, sorted (a member without a name too).
    hashes: Vec<u32>,
}

impl<'a> Names<'a> {
    /// `None` when it is not a SARC archive or a member lies outside it.
    #[must_use]
    pub fn of(p: &'a [u8]) -> Option<Names<'a>> {
        #[cfg(test)]
        TABLES_READ.with(|c| c.set(c.get() + 1));
        let l = layout(p)?;
        let mut all = Vec::with_capacity(l.count);
        let mut hashes = Vec::with_capacity(l.count);
        for i in 0..l.count {
            let r = raw(p, &l, i)?;
            hashes.push(r.hash);
            all.extend(r.name);
        }
        all.sort_unstable();
        hashes.sort_unstable();
        let mut names: Vec<(&[u8], usize)> = Vec::with_capacity(all.len());
        for n in all {
            match names.last_mut() {
                Some((last, k)) if *last == n => *k += 1,
                _ => names.push((n, 1)),
            }
        }
        Some(Names { key: l.key, names, hashes })
    }

    /// How many members of `name` the archive holds ([`put`] replaces a member only when it is one).
    #[must_use]
    pub fn count(&self, name: &str) -> usize {
        self.names.binary_search_by(|(n, _)| (*n).cmp(name.as_bytes())).map_or(0, |i| self.names[i].1)
    }

    /// Whether [`put`] would add `name` as a new member, with `others` (the names put with it) added too: a name of
    /// [`put`]'s rules that the archive lacks, whose hash by the archive's key no member of it and none of `others` has.
    pub fn new_ok<'o>(&self, name: &str, others: impl IntoIterator<Item = &'o str>) -> bool {
        if !name_ok(name) || self.count(name) > 0 {
            return false;
        }
        let h = name_hash(name.as_bytes(), self.key);
        self.hashes.binary_search(&h).is_err() && others.into_iter().all(|o| name_hash(o.as_bytes(), self.key) != h)
    }
}

/// The extension of a name: what follows the last '.' of its last part, the dot included ("" none).
///
/// (The C's comment said its first '.', but its code took the last; the code is kept, as it decided the archives
/// players have.)
fn ext_of(name: &[u8]) -> &[u8] {
    let leaf = name.rsplit(|&c| c == b'/').next().unwrap_or(name);
    leaf.iter().rposition(|&c| c == b'.').map_or(&[][..], |i| &leaf[i..])
}

/// Members put into the archive `base` by their path (a mod's `romfs/<archive>/<member>` files and the members its
/// typed patches change): each [`Put`]'s [`PutStatus`] says what was done. The archive is at most `limit` bytes, nor
/// larger than `base` and the puts together (with each member's padding to its alignment, the data's start rounded up
/// to the largest of them, and an added member's table entry and name).
pub fn put(base: &[u8], puts: &[Put<'_>], limit: usize) -> Result<PutOutput, SarcError> {
    put_read(Archive::read(base).ok_or(SarcError::Unreadable)?, puts, limit)
}

/// [`put`] into an archive read before (taken: its nodes are the new archive's, not copied).
pub fn put_read(base: Archive<'_>, puts: &[Put<'_>], limit: usize) -> Result<PutOutput, SarcError> {
    let Archive { arc: mut b, len } = base;
    let mut status = vec![PutStatus::Not; puts.len()];
    let mut inputs = len as u64 + puts.iter().map(|q| q.data.len() as u64).sum::<u64>();
    let mut added: Vec<Node<'_>> = Vec::new();
    let mut changed = 0;
    for (i, q) in puts.iter().enumerate() {
        if q.data.len() as u64 > u64::from(u32::MAX) {
            continue;
        }
        let name = q.name.as_bytes();
        // (the first node of the name, by name: arc_read sorted them)
        let lo = b.v.partition_point(|n| n.name < name);
        if lo < b.v.len() && b.v[lo].name == name {
            if group(&b.v, lo).len() != 1 {
                continue;
            }
            let nd = &mut b.v[lo];
            if nd.data == q.data {
                status[i] = PutStatus::Same;
                continue;
            }
            nd.data = q.data;
            status[i] = PutStatus::Replaced;
            changed += 1;
        } else {
            if q.only_replace || !name_ok(q.name) || added.iter().any(|a| a.name == name) {
                continue;
            }
            let ext = ext_of(name);
            let align = b.v.iter().filter(|n| ext_of(n.name) == ext).map(|n| n.align).fold(ALIGN_MIN, u32::max);
            let h = name_hash(name, b.key);
            // (another name of the same hash: the game finds a member by its hash first, so it is left out)
            if b.v.iter().chain(&added).any(|n| n.hash == h) {
                continue;
            }
            let at = (b.v.len() + added.len()) as u32;
            added.push(Node { name, data: q.data, hash: h, flags: 1, align, at });
            status[i] = PutStatus::Added;
            changed += 1;
        }
    }
    if changed == 0 {
        return Ok(PutOutput { archive: None, status });
    }
    inputs += added.iter().map(|n| 16 + ((n.name.len() + 4) & !3) as u64).sum::<u64>();
    // (the read's own nodes, the added ones after them: none copied)
    let mut out: Vec<Node<'_>> = b.v;
    out.extend(added);
    inputs += out.iter().map(|n| u64::from(n.align) - 1).sum::<u64>();
    // (and the data's start, which arc_write rounds up to the largest alignment: an offset can give a member up to
    // ALIGN_MAX by chance, which moves the start further than the base's own)
    inputs += out.iter().map(|n| u64::from(n.align)).max().unwrap_or(1) - 1;
    let archive = arc_write(&mut out, b.key, b.version, (limit as u64).min(inputs))?;
    Ok(PutOutput { archive: Some(archive), status })
}

// ---- one archive out of several mods' copies

/// What one copy given to [`merge`] counted.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct CopyStats {
    /// The members of the merged archive that are its own changes.
    pub used: u32,
    /// Its changes the merged archive does not have (another copy's won).
    pub lost: u32,
    /// The game's members it leaves out, left out of the merged archive (the last copy's only).
    pub dropped: u32,
}

/// Two copies' changes of one member, of which one won.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Clash {
    /// The member's name.
    pub member: Vec<u8>,
    /// The copy whose change is not what the archive gets.
    pub loser: usize,
    /// The copy whose change it gets (or, when the last copy left the member out, the last copy).
    pub winner: usize,
}

/// What [`merge`] found.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Merge {
    /// The merged archive and its members' count (a name held several times counts once), `None` when no copy above
    /// the last gives a member (the last copy as it is holds everything: nothing is made).
    pub archive: Option<(Vec<u8>, usize)>,
    /// Each copy's counts, in the copies' order.
    pub copies: Vec<CopyStats>,
    /// Each clash, in the members' order.
    pub clashes: Vec<Clash>,
}

/// One archive out of several mods' copies of it. Each copy is the game's archive `base` with some members changed,
/// added or left out. The merged archive has each member from the copy that changed it:
///
/// - a member is a name; an archive that holds a name several times (the layout archives hold each layout four times)
///   has them taken together, in their order;
/// - a copy changed a member when its bytes differ from the game's, or the game has none of that name (added);
/// - copies are in the mods' order, the last one the lowest in the list: where several changed one member the last of
///   them wins it. Every copy whose change of that member is not the bytes the archive gets has it counted in its
///   `lost`, and a [`Clash`] says so. Two copies with the same bytes for a member do not clash;
/// - a member the game has and the last copy leaves out is left out (as that copy alone would be served), `dropped`
///   counts them; one that only a copy above it leaves out stays;
/// - each member keeps its alignment (the module's doc); the nodes are in the order of their hashes;
/// - the result is never larger than `limit` bytes, nor than the game's archive and the copies together.
///
/// [`SarcError::Unreadable`]: the game's archive is not one this takes; [`SarcError::CopyUnreadable`]: a copy is not.
/// (The C reported the counts and clashes found before it failed too; they are dropped with the error here.)
pub fn merge(base: &[u8], copies: &[&[u8]], limit: usize) -> Result<Merge, SarcError> {
    let mut stats = vec![CopyStats::default(); copies.len()];
    let mut clashes = Vec::new();
    if copies.is_empty() {
        return Ok(Merge { archive: None, copies: stats, clashes });
    }
    let inputs = base.len() as u64 + copies.iter().map(|c| c.len() as u64).sum::<u64>();
    let b = arc_read(base).ok_or(SarcError::Unreadable)?;
    let mut c = Vec::with_capacity(copies.len());
    for (i, p) in copies.iter().enumerate() {
        match arc_read(p) {
            Some(a) if a.key == b.key => c.push(a),
            _ => return Err(SarcError::CopyUnreadable { copy: i }),
        }
    }
    let last = copies.len() - 1;
    let mut at = vec![0usize; copies.len()];
    let mut bat = 0usize;
    let mut out: Vec<Node<'_>> = Vec::new();
    let (mut given, mut count) = (0usize, 0usize);
    // (each copy's change of the name at hand: none when it has the game's, or lacks it)
    let mut changes: Vec<&[Node<'_>]> = vec![&[]; copies.len()];
    loop {
        // (each name once, in the names' order: the archives' lists are sorted by it)
        let mut name: Option<&[u8]> = b.v.get(bat).map(|n| n.name);
        for (i, a) in c.iter().enumerate() {
            if let Some(n) = a.v.get(at[i])
                && name.is_none_or(|m| n.name < m)
            {
                name = Some(n.name);
            }
        }
        let Some(name) = name else { break };
        let game: &[Node<'_>] = if b.v.get(bat).is_some_and(|n| n.name == name) { group(&b.v, bat) } else { &[] };
        bat += game.len();
        let mut chosen = game;
        let (mut who, mut gone): (Option<usize>, bool) = (None, false);
        for (i, a) in c.iter().enumerate() {
            let g: &[Node<'_>] = if a.v.get(at[i]).is_some_and(|n| n.name == name) { group(&a.v, at[i]) } else { &[] };
            at[i] += g.len();
            changes[i] = &[];
            if g.is_empty() {
                // (left out: that counts in the last copy only, the one served whole without the merge)
                if i == last && !game.is_empty() {
                    stats[i].dropped += 1;
                    who = None;
                    gone = true;
                }
                continue;
            }
            if !game.is_empty() && g[0].hash != game[0].hash {
                // (a name above ASCII hashed another way than the game's)
                return Err(SarcError::CopyUnreadable { copy: i });
            }
            if !game.is_empty() && group_same(g, game) {
                continue;
            }
            changes[i] = g;
            chosen = g;
            who = Some(i);
        }
        for (i, g) in changes.iter().enumerate() {
            if !g.is_empty() && (gone || !group_same(g, chosen)) {
                stats[i].lost += 1;
                clashes.push(Clash {
                    member: name.to_vec(),
                    loser: i,
                    winner: if gone { last } else { who.unwrap_or(last) },
                });
            }
        }
        if gone || chosen.is_empty() {
            continue;
        }
        if let Some(w) = who {
            stats[w].used += 1;
            given += usize::from(w < last);
        }
        out.extend_from_slice(chosen);
        count += 1;
    }
    if given == 0 {
        return Ok(Merge { archive: None, copies: stats, clashes });
    }
    let archive = arc_write(&mut out, b.key, b.version, (limit as u64).min(inputs))?;
    Ok(Merge { archive: Some((archive, count)), copies: stats, clashes })
}

/// An archive of `members` for tests and for files this crate makes whole: hash key 0x65, version 0x100, each
/// member's alignment [`ALIGN_MIN`] and flags 1. `None` when it would be too large or a name repeats a hash.
#[must_use]
pub fn build(members: &[(&str, &[u8])]) -> Option<Vec<u8>> {
    let mut nodes: Vec<Node<'_>> = members
        .iter()
        .enumerate()
        .map(|(i, (name, data))| Node {
            name: name.as_bytes(),
            data,
            hash: name_hash(name.as_bytes(), 0x65),
            flags: 1,
            align: ALIGN_MIN,
            at: i as u32,
        })
        .collect();
    arc_write(&mut nodes, 0x65, 0x100, u64::from(u32::MAX)).ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn builds_and_reads_members() {
        let a = build(&[("b/x.txt", b"bee"), ("a.bin", b"\x01\x02")]).unwrap();
        let m = members(&a).unwrap();
        // (written in hash order; each found by name)
        assert_eq!(m.len(), 2);
        assert_eq!(find(&a, b"b/x.txt").unwrap(), [&b"bee"[..]]);
        assert_eq!(find(&a, b"a.bin").unwrap(), [&b"\x01\x02"[..]]);
        assert!(find(&a, b"none").unwrap().is_empty());
        assert_eq!(members(b"SARC"), Err(SarcError::Unreadable));
        let mut broken = a.clone();
        let n = broken.len();
        broken[12..16].copy_from_slice(&(n as u32 + 1).to_le_bytes());
        assert!(members(&broken).is_err(), "the data past the end");
    }

    #[test]
    fn put_replaces_adds_and_refuses() {
        let a = build(&[("Msg/a.msbt", b"old"), ("Msg/b.msbt", b"same")]).unwrap();
        let puts = [
            Put { name: "Msg/a.msbt", data: b"new", only_replace: true },
            Put { name: "Msg/b.msbt", data: b"same", only_replace: false },
            Put { name: "Msg/c.msbt", data: b"added", only_replace: false },
            Put { name: "Msg/d.msbt", data: b"x", only_replace: true },
            Put { name: "Msg/../e", data: b"x", only_replace: false },
            Put { name: "Msg/c.msbt", data: b"twice", only_replace: false },
        ];
        let out = put(&a, &puts, 1 << 20).unwrap();
        use PutStatus::*;
        assert_eq!(out.status, [Replaced, Same, Added, Not, Not, Not]);
        let made = out.archive.unwrap();
        assert_eq!(find(&made, b"Msg/a.msbt").unwrap(), [&b"new"[..]]);
        assert_eq!(find(&made, b"Msg/c.msbt").unwrap(), [&b"added"[..]]);
        let nothing = put(&a, &[Put { name: "Msg/b.msbt", data: b"same", only_replace: false }], 1 << 20).unwrap();
        assert_eq!(nothing.archive, None);
        assert_eq!(put(&a, &puts, 16), Err(SarcError::TooLarge));
    }

    #[test]
    fn put_allows_for_the_data_start_moving_to_the_largest_alignment() {
        // (the data starts at 0x88; m2.bin lies at 0x2000 from it, so it is read as 0x2000-aligned, and the archive
        // written again starts its data at 0x2000: more than the members' own padding gives room for)
        let a = build(&[
            ("m0.bin", &[0u8; 8184]),
            ("m1.bin", b"11111111"),
            ("m2.bin", b"22222222"),
            ("m3.bin", b"33333333"),
        ])
        .unwrap();
        assert_eq!((a.len(), u32_at(&a, 12).unwrap()), (8344, 0x88));
        assert_eq!(member_at(&a, b"m2.bin").0, ALIGN_MAX);
        // (the same size, another 8 bytes)
        let puts = [Put { name: "m1.bin", data: b"one one!", only_replace: true }];
        let out = put(&a, &puts, 256 << 20).unwrap();
        assert_eq!(out.status, [PutStatus::Replaced]);
        let made = out.archive.unwrap();
        assert_eq!(find(&made, b"m1.bin").unwrap(), [&b"one one!"[..]]);
        assert_eq!(find(&made, b"m2.bin").unwrap(), [&b"22222222"[..]]);
        assert_eq!(member_at(&made, b"m2.bin").1 % ALIGN_MAX, 0, "m2.bin keeps its alignment");
        // (the limit still holds to the byte)
        assert_eq!(put(&a, &puts, made.len()).unwrap().archive, Some(made.clone()));
        assert_eq!(put(&a, &puts, made.len() - 1), Err(SarcError::TooLarge));
    }

    #[test]
    fn merge_takes_each_change_and_the_last_wins() {
        let game = build(&[("a", b"A"), ("b", b"B"), ("c", b"C")]).unwrap();
        let one = build(&[("a", b"A1"), ("b", b"B"), ("c", b"C"), ("n", b"N1")]).unwrap();
        let two = build(&[("a", b"A2"), ("b", b"B2"), ("c", b"C")]).unwrap();
        let m = merge(&game, &[&one, &two], 1 << 20).unwrap();
        let (arc, count) = m.archive.unwrap();
        assert_eq!(count, 4);
        assert_eq!(find(&arc, b"a").unwrap(), [&b"A2"[..]]);
        assert_eq!(find(&arc, b"b").unwrap(), [&b"B2"[..]]);
        assert_eq!(find(&arc, b"n").unwrap(), [&b"N1"[..]]);
        assert_eq!(m.copies[0], CopyStats { used: 1, lost: 1, dropped: 0 });
        assert_eq!(m.copies[1], CopyStats { used: 2, lost: 0, dropped: 0 });
        assert_eq!(m.clashes, [Clash { member: b"a".to_vec(), loser: 0, winner: 1 }]);
    }

    #[test]
    fn merge_drops_what_the_last_copy_leaves_out() {
        let game = build(&[("a", b"A"), ("b", b"B")]).unwrap();
        let one = build(&[("a", b"A1"), ("b", b"B")]).unwrap();
        let two = build(&[("b", b"B")]).unwrap();
        let m = merge(&game, &[&one, &two], 1 << 20).unwrap();
        assert_eq!(m.copies[1].dropped, 1);
        assert_eq!(m.copies[0].lost, 1);
        assert!(m.archive.is_none(), "no copy above the last gives a member");
    }

    #[test]
    fn merge_refuses_another_key() {
        let game = build(&[("a", b"A")]).unwrap();
        let mut other = build(&[("a", b"A1")]).unwrap();
        other[0x1C..0x20].copy_from_slice(&0x66u32.to_le_bytes());
        assert_eq!(merge(&game, &[&other], 1 << 20), Err(SarcError::CopyUnreadable { copy: 0 }));
    }

    #[test]
    fn alignment_is_kept() {
        assert_eq!(align_of(0), ALIGN_MAX);
        assert_eq!(align_of(4), ALIGN_MIN);
        assert_eq!(align_of(0x80), 0x80);
        assert_eq!(align_of(0x4000), ALIGN_MAX);
        assert_eq!(ext_of(b"a/b.game__x.bgyml"), b".bgyml");
        assert_eq!(ext_of(b"a.b/c"), b"");
    }

    /// An archive of raw names (a byte of a name may be above ASCII).
    fn raw_archive(members: &[(&[u8], &[u8])]) -> Vec<u8> {
        let mut nodes: Vec<Node<'_>> = members
            .iter()
            .enumerate()
            .map(|(i, (name, data))| Node {
                name,
                data,
                hash: name_hash(name, 0x65),
                flags: 1,
                align: ALIGN_MIN,
                at: i as u32,
            })
            .collect();
        arc_write(&mut nodes, 0x65, 0x100, u64::from(u32::MAX)).unwrap()
    }

    /// One name held `datas.len()` times, in that order.
    fn repeated(datas: &[&[u8]]) -> Vec<u8> {
        let name: &[u8] = b"Layout/A.bflyt";
        let mut nodes: Vec<Node<'_>> = datas
            .iter()
            .enumerate()
            .map(|(i, data)| Node { name, data, hash: name_hash(name, 0x65), flags: 1, align: ALIGN_MIN, at: i as u32 })
            .collect();
        arc_write(&mut nodes, 0x65, 0x100, u64::from(u32::MAX)).unwrap()
    }

    /// `p` with every name's NUL wiped, so the name does not end inside the archive.
    fn unterminated(members: &[(&str, &[u8])]) -> Vec<u8> {
        let mut a = build(members).unwrap();
        let count = usize::from(u16_at(&a, 0x1A).unwrap());
        let names = 0x20 + count * 16 + 8;
        for b in &mut a[names..] {
            if *b == 0 {
                *b = 1;
            }
        }
        a
    }

    /// The member's offset from the data and from the archive's start.
    fn member_at(p: &[u8], name: &[u8]) -> (u32, u32) {
        let count = usize::from(u16_at(p, 0x1A).unwrap());
        let data = u32_at(p, 12).unwrap();
        let names = 0x20 + count * 16 + 8;
        for i in 0..count {
            let e = 0x20 + i * 16;
            let s = names + (u32_at(p, e + 4).unwrap() & 0xFF_FFFF) as usize * 4;
            if crate::bin::cstr_at(p, s).unwrap() == name {
                let lo = u32_at(p, e + 8).unwrap();
                return (lo, data + lo);
            }
        }
        panic!("no {}", String::from_utf8_lossy(name));
    }

    fn refuse(game: &[u8], copies: &[&[u8]], err: SarcError, what: &str) {
        assert_eq!(merge(game, copies, 1 << 20), Err(err), "{what}");
    }

    #[test]
    fn equal_changed_bytes_do_not_clash() {
        // (the higher copy also changes B, so an archive is made; A's bytes are the same in both copies)
        let game = build(&[("Dir/A.bin", b"A"), ("Dir/B.bin", b"B")]).unwrap();
        let one = build(&[("Dir/A.bin", b"X"), ("Dir/B.bin", b"B0")]).unwrap();
        let two = build(&[("Dir/A.bin", b"X"), ("Dir/B.bin", b"B")]).unwrap();
        let m = merge(&game, &[&one, &two], 1 << 20).unwrap();
        assert!(m.clashes.is_empty(), "the same bytes for a member are not a clash: {:?}", m.clashes);
        assert_eq!(m.copies[0].lost, 0);
        let arc = m.archive.unwrap().0;
        assert_eq!(find(&arc, b"Dir/A.bin").unwrap(), [&b"X"[..]]);
        assert_eq!(find(&arc, b"Dir/B.bin").unwrap(), [&b"B0"[..]]);
    }

    #[test]
    fn three_copies_name_only_the_clash_against_the_winner() {
        // (copy 0 changes B and C, copy 1 changes B and C, copy 2 changes C: each loser against the winner only)
        let game = build(&[("Dir/A.bin", b"A"), ("Dir/B.bin", b"B"), ("Dir/C.bin", b"C")]).unwrap();
        let c0 = build(&[("Dir/A.bin", b"A"), ("Dir/B.bin", b"B0"), ("Dir/C.bin", b"C0")]).unwrap();
        let c1 = build(&[("Dir/A.bin", b"A"), ("Dir/B.bin", b"B1"), ("Dir/C.bin", b"C1")]).unwrap();
        let c2 = build(&[("Dir/A.bin", b"A"), ("Dir/B.bin", b"B"), ("Dir/C.bin", b"C2")]).unwrap();
        let m = merge(&game, &[&c0, &c1, &c2], 1 << 20).unwrap();
        assert_eq!(
            m.clashes,
            [
                Clash { member: b"Dir/B.bin".to_vec(), loser: 0, winner: 1 },
                Clash { member: b"Dir/C.bin".to_vec(), loser: 0, winner: 2 },
                Clash { member: b"Dir/C.bin".to_vec(), loser: 1, winner: 2 },
            ]
        );
    }

    #[test]
    fn four_copies_name_only_the_clash_against_the_winner() {
        // (copies 0 and 3 make the same change of A; copy 1 makes another; copy 2 changes B, so an archive is made)
        let game = build(&[("Dir/A.bin", b"A"), ("Dir/B.bin", b"B")]).unwrap();
        let x = build(&[("Dir/A.bin", b"X"), ("Dir/B.bin", b"B")]).unwrap();
        let y = build(&[("Dir/A.bin", b"Y"), ("Dir/B.bin", b"B")]).unwrap();
        let other = build(&[("Dir/A.bin", b"A"), ("Dir/B.bin", b"B2")]).unwrap();
        let m = merge(&game, &[&x, &y, &other, &x], 1 << 20).unwrap();
        assert_eq!(m.clashes, [Clash { member: b"Dir/A.bin".to_vec(), loser: 1, winner: 3 }]);
        assert_eq!(
            m.copies,
            [
                CopyStats { used: 0, lost: 0, dropped: 0 },
                CopyStats { used: 0, lost: 1, dropped: 0 },
                CopyStats { used: 1, lost: 0, dropped: 0 },
                CopyStats { used: 1, lost: 0, dropped: 0 },
            ]
        );
    }

    #[test]
    fn a_repeated_name_is_one_member_and_keeps_its_order() {
        // (the last copy is the game's: the higher copy's group is what an archive is made for)
        let game = repeated(&[b"A", b"B", b"C", b"D"]);
        let one = repeated(&[b"A", b"B2", b"C", b"D"]);
        let two = repeated(&[b"A", b"B", b"C", b"D"]);
        let m = merge(&game, &[&one, &two], 1 << 20).unwrap();
        let (arc, count) = m.archive.unwrap();
        assert_eq!(count, 1, "a name held four times is one member");
        assert_eq!(find(&arc, b"Layout/A.bflyt").unwrap(), [&b"A"[..], &b"B2"[..], &b"C"[..], &b"D"[..]]);
    }

    #[test]
    fn a_nested_archive_is_replaced_whole() {
        // (each mod changes a different file of the archive inside: an inner merge would keep both)
        let game_in = build(&[("x", b"X"), ("y", b"Y")]).unwrap();
        let one_in = build(&[("x", b"X1"), ("y", b"Y")]).unwrap();
        let two_in = build(&[("x", b"X"), ("y", b"Y2")]).unwrap();
        // (k is the higher copy's own change, so an archive is made; n is the lower copy's nested archive, whole)
        let game = build(&[("n", &game_in), ("k", b"K")]).unwrap();
        let one = build(&[("n", &one_in), ("k", b"K1")]).unwrap();
        let two = build(&[("n", &two_in), ("k", b"K")]).unwrap();
        let arc = merge(&game, &[&one, &two], 1 << 20).unwrap().archive.unwrap().0;
        let nested = find(&arc, b"n").unwrap()[0];
        assert_eq!(nested, two_in.as_slice(), "the lower mod's nested archive, whole");
        assert_eq!(find(nested, b"x").unwrap(), [&b"X"[..]], "the higher mod's change of it is not merged in");
        assert_eq!(find(nested, b"y").unwrap(), [&b"Y2"[..]]);
    }

    #[test]
    fn a_name_above_ascii_is_kept_when_its_hash_matches_the_games() {
        let name: &[u8] = b"Dir/\xff.bin";
        let game = raw_archive(&[(name, b"A"), (b"z", b"Z")]);
        let higher = raw_archive(&[(name, b"A"), (b"z", b"Z1")]);
        let last = raw_archive(&[(name, b"A1"), (b"z", b"Z")]);
        let arc = merge(&game, &[&higher, &last], 1 << 20).unwrap().archive.unwrap().0;
        assert_eq!(find(&arc, name).unwrap(), [&b"A1"[..]]);
        let mut flipped = raw_archive(&[(name, b"A1")]);
        flipped[0x20] ^= 1;
        assert_eq!(
            merge(&game, &[&flipped], 1 << 20),
            Err(SarcError::CopyUnreadable { copy: 0 }),
            "the same name hashed another way than the game's"
        );
    }

    #[test]
    fn unreadable_archives_are_refused() {
        let game = build(&[("Dir/A.bin", b"A"), ("Zz/Last.bin", b"Z")]).unwrap();
        let good = build(&[("Dir/A.bin", b"A1"), ("Zz/Last.bin", b"Z")]).unwrap();
        let open = unterminated(&[("Dir/A.bin", b"A1"), ("Zz/Last.bin", b"Z")]);
        refuse(&game, &[&open, &good], SarcError::CopyUnreadable { copy: 0 }, "a name that does not end");
        let mut cut = good.clone();
        cut.truncate(cut.len() - 30);
        refuse(&game, &[&cut], SarcError::CopyUnreadable { copy: 0 }, "a copy cut short");
        let zeros = [0u8; 64];
        refuse(&game, &[&good, &zeros], SarcError::CopyUnreadable { copy: 1 }, "a copy is not a SARC");
        let mut not_game = b"SARX".to_vec();
        not_game.extend(std::iter::repeat_n(0u8, 64));
        refuse(&not_game, &[&good, &good], SarcError::Unreadable, "the game's is not a SARC");
        let mut nameless = good.clone();
        nameless[0x27] = 0;
        refuse(&game, &[&good, &nameless], SarcError::CopyUnreadable { copy: 1 }, "a member without a name");
        let mut other_key = good.clone();
        other_key[0x1C..0x20].copy_from_slice(&0x66u32.to_le_bytes());
        refuse(&game, &[&other_key], SarcError::CopyUnreadable { copy: 0 }, "another hash key");
        let mut nodes = vec![Node {
            name: b"New/N.bin",
            data: b"N",
            hash: name_hash(b"New/N.bin", 0x66),
            flags: 1,
            align: ALIGN_MIN,
            at: 0,
        }];
        let foreign = arc_write(&mut nodes, 0x66, 0x100, u64::from(u32::MAX)).unwrap();
        refuse(&game, &[&foreign], SarcError::CopyUnreadable { copy: 0 }, "another hash key, no name of the game's");
        let mut wrong_hash = good.clone();
        wrong_hash[0x20] ^= 1;
        refuse(&game, &[&good, &wrong_hash], SarcError::CopyUnreadable { copy: 1 }, "a hash that is not its name's");
        let mut added = vec![
            Node {
                name: b"Dir/A.bin",
                data: b"A",
                hash: name_hash(b"Dir/A.bin", 0x65),
                flags: 1,
                align: ALIGN_MIN,
                at: 0,
            },
            Node {
                name: b"New/N.bin",
                data: b"N",
                hash: name_hash(b"New/N.bin", 0x65) ^ 1,
                flags: 1,
                align: ALIGN_MIN,
                at: 1,
            },
        ];
        let added_wrong = arc_write(&mut added, 0x65, 0x100, u64::from(u32::MAX)).unwrap();
        refuse(
            &game,
            &[&added_wrong],
            SarcError::CopyUnreadable { copy: 0 },
            "an added member's hash is not its name's",
        );
        let mut big = good.clone();
        big[6] = 0xFE;
        big[7] = 0xFF;
        refuse(&game, &[&good, &big], SarcError::CopyUnreadable { copy: 1 }, "a big-endian copy");
    }

    #[test]
    fn the_size_limit_holds_to_the_byte() {
        // (b is the higher copy's change, so an archive is made; a is the lower copy's longer member)
        let game = build(&[("a", b"AAAA"), ("b", b"B")]).unwrap();
        let higher = build(&[("a", b"AAAA"), ("b", b"CHANGED")]).unwrap();
        let last = build(&[("a", b"BBBBBBBB"), ("b", b"B")]).unwrap();
        let len = merge(&game, &[&higher, &last], usize::MAX).unwrap().archive.unwrap().0.len();
        assert!(merge(&game, &[&higher, &last], len).is_ok(), "the archive's own size is within the limit");
        assert_eq!(merge(&game, &[&higher, &last], len - 1), Err(SarcError::TooLarge));
    }

    #[test]
    fn written_offsets_are_multiples_of_the_alignment() {
        let mut nodes = vec![
            Node { name: b"a.bin", data: &[7, 8, 9], hash: name_hash(b"a.bin", 0x65), flags: 1, align: 0x80, at: 0 },
            Node { name: b"b.txt", data: b"zz", hash: name_hash(b"b.txt", 0x65), flags: 1, align: ALIGN_MIN, at: 1 },
            Node { name: b"c.bin", data: b"q", hash: name_hash(b"c.bin", 0x65), flags: 1, align: ALIGN_MAX, at: 2 },
        ];
        let buf = arc_write(&mut nodes, 0x65, 0x100, u64::from(u32::MAX)).unwrap();
        for (name, align) in [("a.bin", 0x80u32), ("b.txt", ALIGN_MIN), ("c.bin", ALIGN_MAX)] {
            let (lo, at) = member_at(&buf, name.as_bytes());
            assert_eq!(at % align, 0, "{name} from the archive's start");
            assert_eq!(lo % align, 0, "{name} from the data");
            assert_eq!(at % ALIGN_MIN, 0, "{name}");
        }
        // (an offset whose lowest bit is 0x4000: the alignment kept is the cap, so the two land 0x2000 apart)
        let wide = |b: &[u8], c: &[u8]| {
            let mut n = vec![
                Node { name: b"a.bin", data: b, hash: name_hash(b"a.bin", 0x65), flags: 1, align: 0x4000, at: 0 },
                Node { name: b"b.bin", data: c, hash: name_hash(b"b.bin", 0x65), flags: 1, align: 0x4000, at: 1 },
            ];
            arc_write(&mut n, 0x65, 0x100, u64::from(u32::MAX)).unwrap()
        };
        let game = wide(b"A", b"B");
        let higher = wide(b"Z", b"B");
        let last = wide(b"A", b"B");
        let arc = merge(&game, &[&higher, &last], 1 << 20).unwrap().archive.unwrap().0;
        let (_, at_a) = member_at(&arc, b"a.bin");
        let (_, at_b) = member_at(&arc, b"b.bin");
        assert_eq!(at_a % ALIGN_MAX, 0);
        assert_eq!(at_b % ALIGN_MAX, 0);
        assert_eq!(at_a.abs_diff(at_b), ALIGN_MAX, "0x4000 in the source is written at the cap");
    }
}
