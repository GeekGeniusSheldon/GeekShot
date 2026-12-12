//! NXFormat 0.2/0.3, from https://github.com/fab918/nxformat/blob/main/docs/SPEC.md.
//! Each snapshot is a complete view. Only the newest executable tree is exposed to the builder.
//! Resolve shared block IDs once here, so both RomFS readers need only a run of descriptors per file.
use super::{CopyError, NONE, Nup, Record, Title, read_at};
use crate::le::{le32, le64};
use build_core::{Error, Result};
use sha2::{Digest, Sha256};
use std::{
    fs::File,
    io::{Read, Write},
};

const CRC: crc::Crc<u32> = crc::Crc::<u32>::new(&crc::CRC_32_ISCSI);
const SLICE: usize = 16384;
const BLOCK: usize = 24;

fn bad(what: &str) -> Error {
    Error::player(
        "nx_damaged",
        format!("Could not read the .nx archive ({what}). Check the file with NXConvert or choose the original .nup."),
    )
}

fn require(ok: bool, what: &str) -> Result<()> {
    if ok { Ok(()) } else { Err(bad(what)) }
}

fn range(b: &[u8], at: u64, n: u64) -> Result<&[u8]> {
    b.get(at as usize..).and_then(|v| v.get(..n as usize)).ok_or_else(|| bad("table range"))
}

fn row(b: &[u8], i: u32, width: usize) -> Result<&[u8]> {
    range(b, u64::from(i) * width as u64, width as u64)
}

fn table(b: &[u8], off: usize, count: usize, width: u64) -> Result<&[u8]> {
    range(b, le64(b, off), u64::from(le32(b, count)) * width)
}

pub(crate) fn header(file: &File) -> Result<[u8; 256]> {
    let page = |at| {
        let mut page = [0; 4096];
        if read_at(file, &mut page, at).ok() != Some(page.len()) || page[256..].iter().any(|&b| b != 0) {
            return None;
        }
        let h: [u8; 256] = page[..256].try_into().unwrap();
        (&h[..4] == b"NXAR" && CRC.checksum(&h[..252]) == le32(&h, 252)).then_some(h)
    };
    let h = match (page(0), page(4096)) {
        (None, None) => return Err(bad("neither header is intact")),
        (Some(h), None) | (None, Some(h)) => h,
        (Some(a), Some(b)) => {
            let (x, y) = (le64(&a, 216), le64(&b, 216));
            require(x != y || a == b, "conflicting headers")?;
            if y > x { b } else { a }
        }
    };
    if !matches!(le32(&h, 4), 0x20000 | 0x30000)
        || le32(&h, 8) != 256
        || le32(&h, 12) != 1
        || le32(&h, 224) != 16384
        || h[228..252] != [0; 24]
    {
        return Err(Error::player(
            "nx_unsupported",
            "This .nx uses an unsupported version or feature. Choose an NX 0.2 or 0.3 archive or the original .nup.",
        ));
    }
    Ok(h)
}

#[derive(Debug)]
pub(crate) struct Blocks {
    pub(crate) header: [u8; 256],
    refs: Vec<u8>,
    checks: Vec<u8>,
}

impl Blocks {
    pub(crate) fn append(&self, out: &mut Vec<u8>) {
        out.extend(self.header);
        out.extend(&self.refs);
        out.extend(&self.checks);
    }

    pub(crate) fn from_index(raw: &[u8], len: u64) -> Result<Self> {
        let h: [u8; 256] = range(raw, 0, 256)?.try_into().unwrap();
        require(le64(&h, 16) == len, "indexed generation size")?;
        let tail = &raw[256..];
        let split = tail.len().checked_sub(le64(&h, 112) as usize).ok_or_else(|| bad("index length"))?;
        let (refs, checks) = tail.split_at(split);
        require(refs.len().is_multiple_of(BLOCK), "index length")?;
        for b in refs.as_chunks::<BLOCK>().0 {
            validate_block(b, len, checks.len())?;
        }
        Ok(Self { header: h, refs: refs.to_vec(), checks: checks.to_vec() })
    }

    fn run(&self, first: u64, count: u64) -> Result<&[u8]> {
        let at = first.checked_mul(BLOCK as u64).ok_or_else(|| bad("block offset"))?;
        let len = count.checked_mul(BLOCK as u64).ok_or_else(|| bad("block count"))?;
        range(&self.refs, at, len)
    }

    pub(crate) fn fits(&self, first: u64, count: u64, size: u64) -> bool {
        let Ok(run) = self.run(first, count) else { return false };
        let Some((last, full)) = run.as_chunks::<BLOCK>().0.split_last() else { return size == 0 };
        let tail = le32(last, 12);
        let Some(first) = full.first() else { return u64::from(tail) == size };
        let chunk = le32(first, 12);
        chunk >= 65536
            && chunk.is_power_of_two()
            && tail <= chunk
            && (count - 1) * u64::from(chunk) + u64::from(tail) == size
            && full.iter().all(|b| le32(b, 12) == chunk)
    }

    // A prefix of a raw block needs just the integrity slices it touches. A frame is always decoded whole.
    fn read_block(&self, file: &File, b: &[u8], want: usize) -> Result<Vec<u8>> {
        let logical = le32(b, 12) as usize;
        let stored =
            if b[16] == 0 { want.min(logical).next_multiple_of(SLICE).min(logical) } else { le32(b, 8) as usize };
        let mut data = vec![0; stored];
        require(read_at(file, &mut data, le64(b, 0)).ok() == Some(stored), "short block")?;
        if b[16] == 1 {
            // Bound the decoder's window before it allocates. A single-segment frame uses the
            // content size as its window, other frames carry a separate window descriptor.
            require(data.len() >= 6 && data[..4] == crate::zstd::MAGIC && data[4] & 3 == 0, "zstd header")?;
            let mut head = [0; 18];
            let n = data.len().min(head.len());
            head[..n].copy_from_slice(&data[..n]);
            require(
                crate::zstd::frame_content_size(&head) == Some(logical as u64) && (data[4] & 32 != 0 || data[5] <= 80),
                "zstd block size",
            )?;
            let mut decoder = ruzstd::decoding::StreamingDecoder::new(&data[..]).map_err(|_| bad("zstd frame"))?;
            let mut decoded = Vec::with_capacity(logical);
            (&mut decoder).take(logical as u64 + 1).read_to_end(&mut decoded).map_err(|_| bad("zstd block"))?;
            let (rest, frame) = decoder.into_parts();
            require(rest.is_empty() && decoded.len() == logical, "zstd frame length")?;
            if let Some(sum) = frame.get_checksum_from_data() {
                require(Some(sum) == frame.get_calculated_checksum(), "zstd checksum")?;
            }
            data = decoded;
        }
        for (i, s) in data.chunks(SLICE).enumerate() {
            require(CRC.checksum(s) == le32(&self.checks, 4 * (le32(b, 20) as usize + i)), "block CRC-32C")?;
        }
        data.truncate(want);
        Ok(data)
    }

    pub(crate) fn read(&self, file: &File, first: u64, count: u64, mut want: usize) -> Result<Vec<u8>> {
        let mut out = Vec::new();
        for b in self.run(first, count)?.as_chunks::<BLOCK>().0 {
            if want == 0 {
                break;
            }
            let bytes = self.read_block(file, b, want)?;
            want -= bytes.len();
            out.extend(bytes);
        }
        Ok(out)
    }

    pub(super) fn copy(&self, file: &File, r: &Record, sink: &mut dyn Write) -> std::result::Result<(), CopyError> {
        let mut digest = Sha256::new();
        for b in self.run(r.offset, r.stored)?.as_chunks::<BLOCK>().0 {
            let bytes = self.read_block(file, b, le32(b, 12) as usize)?;
            digest.update(&bytes);
            sink.write_all(&bytes).map_err(CopyError::Sink)?;
        }
        require(digest.finalize()[..] == r.hash, "file SHA-256")?;
        Ok(())
    }
}

fn validate_block(b: &[u8], end: u64, checks: usize) -> Result<()> {
    let (at, stored, size, first) = (le64(b, 0), le32(b, 8), le32(b, 12), le32(b, 20) as usize);
    require(
        at >= 8192
            && at.is_multiple_of(16)
            && at.checked_add(stored.into()).is_some_and(|e| e <= end)
            && (1..=1114112).contains(&stored)
            && (1..=1048576).contains(&size)
            && matches!(le32(b, 16), 0 | 1)
            && (b[16] == 1 || stored == size)
            && (first + (size as usize).div_ceil(SLICE)) * 4 <= checks,
        "invalid block descriptor",
    )
}

pub(super) fn open(n: &mut Nup) -> Result<()> {
    let h = header(n.file())?;
    n.declared_size = le64(&h, 16);
    if n.declared_size > n.len {
        return Err(Error::player(
            "nup_incomplete",
            "The .nx archive ends early. Wait for the copy to finish or copy it again.",
        ));
    }
    let end = 8192u64.checked_add(le64(&h, 64)).ok_or_else(|| bad("data size"))?;
    let mut last = end;
    let mut section = |at: u64, size: u64, max: u64| -> Result<Vec<u8>> {
        require(
            at >= last
                && at.is_multiple_of(16)
                && size <= max
                && at.checked_add(size).is_some_and(|e| e <= n.declared_size),
            "section bounds",
        )?;
        last = at + size;
        let mut v = vec![0; size as usize];
        n.read_exact_at(&mut v, at)?;
        Ok(v)
    };
    let cat = section(le64(&h, 24), le64(&h, 32), 16 << 20)?;
    let m = section(le64(&h, 72), le64(&h, 80), 256 << 20)?;
    let count = le64(&h, 96);
    require(le64(&h, 56) == 8192 && count <= 4_000_000, "block count")?;
    let blocks = section(le64(&h, 88), count * 24, 96 << 20)?;
    let checks = section(le64(&h, 104), le64(&h, 112), 128 << 20)?;
    require(
        last == n.declared_size
            && Sha256::digest(&cat)[..] == h[120..152]
            && Sha256::digest(&m)[..] == h[152..184]
            && Sha256::new().chain_update(&blocks).chain_update(&checks).finalize()[..] == h[184..216],
        "metadata SHA-256",
    )?;
    let mut next = 8192;
    let mut check = 0;
    for b in blocks.as_chunks::<BLOCK>().0 {
        validate_block(b, end, checks.len())?;
        require(le64(b, 0) >= next && le32(b, 20) as usize == check, "block order")?;
        next = le64(b, 0) + u64::from(le32(b, 8));
        check += (le32(b, 12) as usize).div_ceil(SLICE);
    }
    require(next == end && check * 4 == checks.len(), "data or checksum length")?;
    n.toc_sha256 = Sha256::digest(h).into();
    let mut map = Blocks { header: h, refs: Vec::new(), checks };
    let title = manifest(n, &cat, &m, &blocks, &mut map)?;
    n.titles.push(title);
    n.nx = Some(map);
    Ok(())
}

// Presentation metadata is optional. Read it only when the caller asks for the title.
pub(crate) fn icon(n: &Nup, h: &[u8]) -> Result<Option<Vec<u8>>> {
    if n.nx_icon == NONE {
        return Ok(None);
    }
    let (at, size) = (le64(h, 40), le64(h, 48));
    require(
        at >= 8192 + le64(h, 64)
            && at.is_multiple_of(16)
            && (32..=64 << 20).contains(&size)
            && at.checked_add(size).is_some_and(|end| end <= le64(h, 24)),
        "media bounds",
    )?;
    let mut media = vec![0; size as usize];
    n.read_exact_at(&mut media, at)?;
    require(&media[..4] == b"NXMD" && n.nx_icon < le32(&media, 16), "media header")?;
    let rec = row(&media[32..], n.nx_icon, 64)?;
    if le32(rec, 0) != 2 {
        return Ok(None);
    }
    let jpeg = range(&media, le64(rec, 20), le64(rec, 4))?;
    require(jpeg.len() <= 16 << 20 && Sha256::digest(jpeg)[..] == rec[28..60], "icon digest")?;
    Ok(jpeg.starts_with(&[0xff, 0xd8, 0xff]).then(|| jpeg.to_vec()))
}

fn catalog(n: &mut Nup, cat: &[u8], dirs: &[u8], entries: &[u8], pool: u64) -> Result<(Title, u64)> {
    require(
        cat.len() >= 128 && &cat[..8] == b"NXCT\x01\0\x80\0" && le64(cat, 8) == cat.len() as u64,
        "catalog header",
    )?;
    for ext in table(cat, 88, 40, 32)?.as_chunks::<32>().0 {
        if le32(ext, 4) & 1 != 0 && !matches!(le32(ext, 0), 0x10004 | 0x10005 | 0x10008) {
            return Err(Error::player(
                "nx_unsupported",
                "This .nx archive needs an unknown extension. Choose the original .nup.",
            ));
        }
    }
    let apps = table(cat, 48, 20, 80)?;
    let programs = table(cat, 56, 24, 64)?;
    let snapshots = table(cat, 64, 28, 120)?;
    // Directory entries are sorted by name. Probe just the three required paths before
    // ranking a snapshot, then fully validate the selected tree in manifest().
    let child = |id, kind, wanted: &[u8]| -> Result<Option<u32>> {
        let d = row(dirs, id, 16)?;
        let children = range(entries, u64::from(le32(d, 0)) * 24, u64::from(le32(d, 4)) * 24)?;
        let mut rows = children.as_chunks::<24>().0;
        while !rows.is_empty() {
            let mid = rows.len() / 2;
            let e = &rows[mid];
            let at = le64(e, 0).checked_sub(pool).ok_or_else(|| bad("name offset"))?;
            match range(&n.strings, at, le32(e, 8).into())?.cmp(wanted) {
                std::cmp::Ordering::Less => rows = &rows[mid + 1..],
                std::cmp::Ordering::Greater => rows = &rows[..mid],
                std::cmp::Ordering::Equal => return Ok((le32(e, 16) == kind).then(|| le32(e, 12))),
            }
        }
        Ok(None)
    };
    let mut best = None;
    for s in snapshots.as_chunks::<120>().0 {
        if !matches!(s[4], 0 | 1 | 3) {
            continue;
        }
        let program = row(programs, le32(s, 0), 64)?;
        let app = row(apps, le32(program, 8), 80)?;
        if program[12] == 1 || app[8] == 1 {
            continue;
        }
        let id = le64(app, 0);
        let rank = (id == crate::title::GAME_ID, le32(s, 8));
        if best.is_some_and(|(old, _, _)| rank <= old) {
            continue;
        }
        let root = le32(s, 12);
        let Some(exefs) = child(root, 1, b"exefs")? else { continue };
        if child(root, 1, b"romfs")?.is_some() && child(exefs, 2, b"main")?.is_some() {
            best = Some((rank, s, app));
        }
    }
    let Some((_, snap, app)) = best else { return Err(unsupported()) };
    n.nx_icon = le32(app, 44);
    let pool = range(cat, le64(cat, 96), le64(cat, 104))?;
    if le32(app, 28) != NONE {
        let name = range(pool, le32(app, 28).into(), le32(app, 32).into())?;
        n.nx_name = crate::title::clean(&String::from_utf8_lossy(name));
    }
    Ok((
        Title {
            index: 0,
            id: le64(app, 0),
            root: le32(snap, 12),
            version: le32(snap, 8),
            exefs: NONE,
            romfs: NONE,
            meta: (0, 0),
        },
        le64(snap, 16),
    ))
}

fn unsupported() -> Error {
    Error::player(
        "nx_unsupported",
        "This .nx needs a game tree with exefs/main and romfs. Choose the original .nup or an archive made with NXConvert pack-nup.",
    )
}

fn manifest(n: &mut Nup, cat: &[u8], m: &[u8], blocks: &[u8], map: &mut Blocks) -> Result<Title> {
    require(m.len() >= 96 && &m[..8] == b"NXMF\x01\0\x60\0" && le64(m, 8) == m.len() as u64, "manifest header")?;
    let dirs = table(m, 32, 16, 16)?;
    let files = table(m, 40, 20, 64)?;
    let entries = table(m, 48, 24, 24)?;
    let refs = table(m, 56, 28, 4)?;
    require(refs.len() <= 16 << 20, "too many block references")?;
    let pool = le64(m, 64);
    n.strings = range(m, pool, le64(m, 72))?.to_vec();
    let (mut t, expected) = catalog(n, cat, dirs, entries, pool)?;
    let nd = le32(m, 16);
    let mut seen = vec![false; nd as usize];
    let mut used = vec![false; files.len() / 64];
    n.dirs.resize(nd as usize, [0; 4]);
    let mut pending = vec![(t.root, 0, 0)];
    let mut total = 0u64;
    while let Some((id, depth, prefix)) = pending.pop() {
        let d = row(dirs, id, 16)?;
        require(
            depth < 256 && !std::mem::replace(&mut seen[id as usize], true),
            "repeated or deeply nested directory",
        )?;
        require(n.kids.len() + le32(d, 4) as usize <= entries.len() / 24, "overlapping directories")?;
        let children = range(entries, u64::from(le32(d, 0)) * 24, u64::from(le32(d, 4)) * 24)?;
        n.dirs[id as usize][2] = n.kids.len() as u32;
        n.dirs[id as usize][3] = le32(d, 4);
        let mut previous = "";
        for e in children.as_chunks::<24>().0 {
            let at = le64(e, 0).checked_sub(pool).ok_or_else(|| bad("name offset"))?;
            let len = le32(e, 8);
            let name = std::str::from_utf8(range(&n.strings, at, len.into())?).map_err(|_| bad("name encoding"))?;
            require(
                prefix + len <= 4096 && name > previous && !name.contains('/') && le32(e, 16) == u32::from(e[16]),
                "directory entry",
            )?;
            super::package_parts(name)?;
            previous = name;
            let target = le32(e, 12);
            match e[16] {
                1 => {
                    let dir = n.dirs.get_mut(target as usize).ok_or_else(|| bad("directory ID"))?;
                    dir[0] = at as u32;
                    dir[1] = len;
                    if id == t.root {
                        match name {
                            "exefs" => t.exefs = target,
                            "romfs" => t.romfs = target,
                            _ => {}
                        }
                    }
                    n.kids.push(target);
                    pending.push((target, depth + 1, prefix + len + 1));
                }
                2 => {
                    let f = row(files, target, 64)?;
                    require(!std::mem::replace(&mut used[target as usize], true), "repeated file")?;
                    let size = le64(f, 0);
                    total = total.checked_add(size).ok_or_else(|| bad("snapshot size"))?;
                    let count = le32(f, 12);
                    require((16..=20).contains(&le32(f, 16)), "chunk size")?;
                    let chunk = 1u64 << f[16];
                    require(size.div_ceil(chunk) == u64::from(count), "file block count")?;
                    let offset = (map.refs.len() / BLOCK) as u64;
                    let run = range(refs, u64::from(le32(f, 8)) * 4, u64::from(count) * 4)?;
                    require(offset + u64::from(count) <= refs.len() as u64 / 4, "repeated references")?;
                    for (i, r) in run.as_chunks::<4>().0.iter().enumerate() {
                        let b = row(blocks, le32(r, 0), BLOCK)?;
                        require(u64::from(le32(b, 12)) == chunk.min(size - i as u64 * chunk), "block length")?;
                        map.refs.extend(b);
                    }
                    n.kids.push(nd + n.files.len() as u32);
                    n.files.push(Record {
                        name: (at as u32, len),
                        offset,
                        stored: count.into(),
                        size,
                        codec: 2,
                        hash: f[20..52].try_into().unwrap(),
                        flags: 0,
                        reserved: [0; 14],
                    });
                }
                _ => return Err(bad("entry type")),
            }
        }
    }
    require(total == expected, "snapshot size")?;
    if t.exefs == NONE || t.romfs == NONE {
        return Err(unsupported());
    }
    Ok(t)
}
