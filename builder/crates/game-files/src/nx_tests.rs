//! A synthetic NX 0.2 tree, with two references to one raw block followed by a zstd block.
//! cargo test -p game-files nx_tests
use super::*;
use crate::nup::tests::scratch;
use sha2::{Digest, Sha256};
use std::fs;

fn put(b: &mut [u8], at: usize, n: usize) {
    b[at..at + 4].copy_from_slice(&(n as u32).to_le_bytes());
}

fn append(out: &mut Vec<u8>, section: &[u8]) -> usize {
    out.resize(out.len().next_multiple_of(16), 0);
    let offset = out.len();
    out.extend(section);
    offset
}

fn header(h: &mut [u8]) {
    let sum = crc::Crc::<u32>::new(&crc::CRC_32_ISCSI).checksum(&h[..252]);
    put(h, 252, sum as usize);
}

fn archive() -> Vec<u8> {
    fixture(false)
}

fn fixture(bad_checksum: bool) -> Vec<u8> {
    let mut out = vec![0; 8192];
    let mut main = vec![0; 96];
    main[..4].copy_from_slice(b"NSO0");
    main[64..68].copy_from_slice(&[0xe0, 0xf3, 0xcc, 0xfa]);
    let raw = vec![7; 65536];
    let tail = b"tail";
    let mut blocks = vec![0; 3 * 24];
    let mut checks = Vec::new();
    for (i, data) in [main.as_slice(), raw.as_slice(), tail].into_iter().enumerate() {
        let mut stored = if i == 1 { data.to_vec() } else { crate::testkit::raw_frame(data, 16) };
        if bad_checksum && i == 0 {
            stored[4] |= 4;
            stored.extend([0; 4]);
        }
        let at = append(&mut out, &stored);
        let row = &mut blocks[i * 24..];
        put(row, 0, at);
        put(row, 8, stored.len());
        put(row, 12, data.len());
        row[16] = u8::from(i != 1);
        put(row, 20, checks.len() / 4);
        for slice in data.chunks(16384) {
            checks.extend(crc::Crc::<u32>::new(&crc::CRC_32_ISCSI).checksum(slice).to_le_bytes());
        }
    }
    let data_size = out.len() - 8192;
    // Optional icon, outside the executable data.
    let mut media = vec![0; 100];
    media[..8].copy_from_slice(b"NXMD\x01\0\x20\0");
    for (at, v) in [(8, 100), (16, 1), (24, 96), (32, 2), (36, 4), (52, 96)] {
        put(&mut media, at, v);
    }
    let jpeg = [0xff, 0xd8, 0xff, 0xd9];
    media[96..].copy_from_slice(&jpeg);
    media[60..92].copy_from_slice(&Sha256::digest(jpeg));
    let media_at = append(&mut out, &media);

    // Base has an empty RomFS. Only the first update has both main and big.bin.
    // The next update has no executable and the final snapshot is DLC.
    let mut cat = vec![0; 752];
    cat[..8].copy_from_slice(b"NXCT\x01\0\x80\0");
    for (off, v) in [
        (8, 752),
        (20, 1),
        (24, 1),
        (28, 4),
        (48, 128),
        (56, 208),
        (64, 272),
        (96, 752),
        (128, 1),
        (136, 770),
        (144, 1),
        (152, 4),
        (196, 1),
        (208, 1),
        (244, 4),
    ] {
        put(&mut cat, off, v);
    }
    for off in [156, 164, 184, 248] {
        put(&mut cat, off, u32::MAX as usize);
    }
    for (i, (kind, root, size)) in [(0, 3, 96), (1, 0, 96 + 131076), (1, 6, 0), (2, 9, 0)].into_iter().enumerate() {
        let at = 272 + i * 120;
        cat[at + 4] = kind;
        put(&mut cat, at + 8, i * 65536);
        put(&mut cat, at + 12, root);
        put(&mut cat, at + 16, size);
        put(&mut cat, at + 24, u32::MAX as usize);
    }
    let dirs = [(0, 2), (2, 1), (3, 1), (4, 2), (6, 1), (7, 0), (7, 2), (9, 0), (9, 0), (9, 0)];
    let children = [
        ("exefs", 1, 1),
        ("romfs", 2, 1),
        ("main", 0, 2),
        ("big.bin", 1, 2),
        ("exefs", 4, 1),
        ("romfs", 5, 1),
        ("main", 0, 2),
        ("exefs", 7, 1),
        ("romfs", 8, 1),
    ];
    let files = 96 + dirs.len() * 16;
    let entries = files + 2 * 64;
    let refs = entries + children.len() * 24;
    let pool = refs + 4 * 4;
    let mut m = vec![0; pool];
    m[..8].copy_from_slice(b"NXMF\x01\0\x60\0");
    for (off, v) in [
        (16, dirs.len()),
        (20, 2),
        (24, children.len()),
        (28, 4),
        (32, 96),
        (40, files),
        (48, entries),
        (56, refs),
        (64, pool),
    ] {
        put(&mut m, off, v);
    }
    for (i, (start, count)) in dirs.into_iter().enumerate() {
        put(&mut m, 96 + i * 16, start);
        put(&mut m, 100 + i * 16, count);
    }
    let data = [raw.as_slice(), &raw, tail].concat();
    for (i, (bytes, start, count)) in [(&main, 0, 1), (&data, 1, 3)].into_iter().enumerate() {
        let f = &mut m[files + i * 64..];
        put(f, 0, bytes.len());
        put(f, 8, start);
        put(f, 12, count);
        put(f, 16, 16);
        f[20..52].copy_from_slice(&Sha256::digest(bytes));
    }
    for (i, (name, id, kind)) in children.into_iter().enumerate() {
        let start = m.len();
        let e = &mut m[entries + i * 24..];
        put(e, 0, start);
        put(e, 8, name.len());
        put(e, 12, id);
        e[16] = kind;
        m.extend(name.as_bytes());
    }
    for (i, id) in [0, 1, 1, 2].into_iter().enumerate() {
        put(&mut m, refs + 4 * i, id);
    }
    let len = m.len();
    put(&mut m, 8, len);
    put(&mut m, 72, len - pool);
    let mut h = [0; 256];
    h[..8].copy_from_slice(b"NXAR\0\0\x02\0");
    for (off, v) in [
        (8, 256),
        (12, 1),
        (24, append(&mut out, &cat)),
        (32, cat.len()),
        (40, media_at),
        (48, media.len()),
        (56, 8192),
        (64, data_size),
        (72, append(&mut out, &m)),
        (80, m.len()),
        (88, append(&mut out, &blocks)),
        (96, 3),
        (104, append(&mut out, &checks)),
        (112, checks.len()),
        (16, out.len()),
        (224, 16384),
    ] {
        put(&mut h, off, v);
    }
    h[120..152].copy_from_slice(&Sha256::digest(cat));
    h[152..184].copy_from_slice(&Sha256::digest(m));
    h[184..216].copy_from_slice(&Sha256::digest([blocks, checks].concat()));
    header(&mut h);
    out[..256].copy_from_slice(&h);
    out[4096..4352].copy_from_slice(&h);
    out
}

#[test]
fn nx_check_extract_and_play() {
    let d = scratch("nx-read");
    let p = d.join("game.NX");
    let mut bytes = archive();
    bytes[0] = 0; // only the second page survives
    fs::write(&p, &bytes).unwrap();
    assert!(crate::checks::check(Some(&p), None).unwrap().0);
    let n = Nup::open(&p).unwrap();
    let t = n.pick_title(None).unwrap();
    assert_eq!(t.version, 65536);
    crate::nup::extract(&n, t, &d, Some(Part::Romfs), &mut |_| {}).unwrap();
    let want = [vec![7; 131072], b"tail".to_vec()].concat();
    assert_eq!(fs::read(d.join("romfs/big.bin")).unwrap(), want);
    index(&n, t, &d, &mut |_| {}).unwrap();
    let path = d.join(INDEX_FILE);
    // An interrupted edit appended bytes and wrote a torn first page. Its header CRC is
    // valid, but its padding is damaged. Both index readers still have the original slot.
    bytes.copy_within(4096..4352, 0);
    put(&mut bytes, 216, 1);
    header(&mut bytes[..256]);
    bytes[4095] = 1;
    bytes.extend([1; 128]);
    fs::write(&p, &bytes).unwrap();
    let idx = Index::open(&path).unwrap();
    assert_eq!(idx.read("big.bin").unwrap(), want);
    #[cfg(unix)]
    {
        let cc = std::env::var("CC").unwrap_or_else(|_| "cc".into());
        let repo = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..");
        let exe = d.join("reader");
        assert!(tests::build_c(
            &cc,
            &repo,
            &d,
            &exe,
            &["builder/crates/game-files/testdata/romfs_test.c", "host/zs.c", "host/romfs.c", "host/romfs_index.c"],
            &["-DHOS_ZS_ALONE"]
        ));
        assert!(std::process::Command::new(&exe).arg("nx").arg(&path).status().unwrap().success());
    }
    // Same total length, but a short block in the middle would break direct seeks.
    let mut raw = fs::read(&path).unwrap();
    let table = (HEADER + le32(&raw, 56) as usize).next_multiple_of(8);
    let tail = table + idx.entries().len() * ENTRY + le32(&raw, 60) as usize;
    let start = tail + 256 + idx.entries()[0].offset as usize * 24;
    raw[start..start + 72].rotate_left(24);
    let bad = d.join("uneven.idx");
    fs::write(&bad, raw).unwrap();
    assert!(Index::open(&bad).is_err());
    #[cfg(unix)]
    assert!(std::process::Command::new(d.join("reader")).arg("bad").arg(bad).status().unwrap().success());
    bytes[8192 + 112 + 65535] ^= 1; // last slice of the shared raw block
    fs::write(&p, &bytes).unwrap();
    assert!(idx.read("big.bin").is_err());
    #[cfg(unix)]
    assert!(std::process::Command::new(d.join("reader")).arg("nx-bad").arg(&path).status().unwrap().success());
    bytes[4095] = 0; // the new generation is now committed
    fs::write(&p, &bytes).unwrap();
    #[cfg(unix)]
    assert!(std::process::Command::new(d.join("reader")).arg("nx-stale").arg(&path).status().unwrap().success());
    drop(idx);
    drop(n);
    fs::remove_dir_all(d).unwrap();
}

#[test]
fn nx_rejects_damaged_tables() {
    let d = scratch("nx-bad");
    let p = d.join("game.nx");
    let mut b = archive();
    *b.last_mut().unwrap() ^= 1;
    fs::write(&p, b).unwrap();
    assert!(Nup::open(&p).is_err());
    fs::remove_dir_all(d).unwrap();
}

#[test]
fn nx_rejects_a_bad_frame_checksum_even_when_the_data_matches() {
    let d = scratch("nx-checksum");
    let p = d.join("game.nx");
    fs::write(&p, fixture(true)).unwrap();
    let error = crate::checks::check(Some(&p), None).unwrap_err();
    assert!(error.to_string().contains("checksum"), "{error}");
    fs::remove_dir_all(d).unwrap();
}

#[test]
fn nx_changed_generation_invalidates_the_index() {
    let d = scratch("nx-generation");
    let p = d.join("game.nx");
    let mut b = archive();
    fs::write(&p, &b).unwrap();
    let n = Nup::open(&p).unwrap();
    index(&n, n.pick_title(None).unwrap(), &d, &mut |_| {}).unwrap();
    drop(n);
    put(&mut b, 4096 + 216, 1);
    header(&mut b[4096..4352]);
    fs::write(&p, &b).unwrap();
    assert_eq!(Index::open(&d.join(INDEX_FILE)).unwrap_err().code(), "nup_moved");
    // Same generation, conflicting metadata.
    put(&mut b, 216, 1);
    b[120] ^= 1;
    header(&mut b[..256]);
    fs::write(&p, b).unwrap();
    assert!(Nup::open(&p).is_err());
    fs::remove_dir_all(d).unwrap();
}

#[test]
fn nx_index_ignores_an_uncommitted_tail_but_rejects_truncation() {
    let d = scratch("nx-tail");
    let p = d.join("game.nx");
    let mut b = archive();
    let end = b.len();
    b.extend([0; 128]);
    fs::write(&p, &b).unwrap();
    let n = Nup::open(&p).unwrap();
    index(&n, n.pick_title(None).unwrap(), &d, &mut |_| {}).unwrap();
    let path = d.join(INDEX_FILE);
    assert_eq!(identity(&path).unwrap().0, end as u64);
    fs::write(&p, &b[..end]).unwrap();
    assert!(Index::open(&path).is_ok());
    fs::write(&p, &b[..end - 1]).unwrap();
    assert_eq!(Index::open(&path).unwrap_err().code(), "nup_moved");
    drop(n);
    fs::remove_dir_all(d).unwrap();
}

#[test]
fn nx_bad_page_padding_is_not_a_new_generation() {
    let d = scratch("nx-padding");
    let p = d.join("game.nx");
    let mut b = archive();
    put(&mut b, 216, 1);
    header(&mut b[..256]);
    b[256] = 1;
    fs::write(&p, &b).unwrap();
    assert_eq!(Nup::open(&p).unwrap().toc_sha256[..], Sha256::digest(&b[4096..4352])[..]);
    b[8191] = 1;
    fs::write(&p, b).unwrap();
    assert!(Nup::open(&p).is_err());
    fs::remove_dir_all(d).unwrap();
}

#[test]
fn nx_damaged_icon_is_only_a_metadata_error() {
    let d = scratch("nx-icon");
    let p = d.join("game.nx");
    let mut b = archive();
    let media = le64(&b, 40) as usize;
    fs::write(&p, &b).unwrap();
    assert!(crate::title::from_nup(&Nup::open(&p).unwrap()).unwrap().unwrap().1.is_some());
    b[media + 99] ^= 1;
    fs::write(&p, b).unwrap();
    assert!(crate::checks::check(Some(&p), None).unwrap().0);
    assert!(crate::title::from_nup(&Nup::open(&p).unwrap()).is_err());
    fs::remove_dir_all(d).unwrap();
}
