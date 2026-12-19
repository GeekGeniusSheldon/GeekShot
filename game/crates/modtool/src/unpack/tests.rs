//! RAR and 7z archives made here, byte by byte (RAR 4, stored) or with the 7z writer, and ZIPs: what a hostile mod
//! download could hold is refused, and nothing is written outside the folder it is unpacked into.

use std::path::{Path, PathBuf};

use super::{ENTRIES, FREE, Format, unpack};
use crate::ops::OpError;
use crate::testing::Scratch;

fn crc32(data: &[u8]) -> u32 {
    let mut crc = !0u32;
    for &byte in data {
        crc ^= u32::from(byte);
        for _ in 0..8 {
            crc = if crc & 1 != 0 { (crc >> 1) ^ 0xEDB8_8320 } else { crc >> 1 };
        }
    }
    !crc
}

/// A RAR 4 block: its header's CRC (the low half of a CRC-32 over the rest of the header) put in front.
fn block(header: &[u8]) -> Vec<u8> {
    let mut out = ((crc32(header) & 0xffff) as u16).to_le_bytes().to_vec();
    out.extend_from_slice(header);
    out
}

pub(crate) struct RarEntry<'a> {
    pub name: &'a str,
    pub data: &'a [u8],
    /// 3: Unix, 2: Windows.
    pub host: u8,
    pub attributes: u32,
    pub directory: bool,
    /// The size the header claims (the data's own when `None`).
    pub declared: Option<u32>,
}

impl<'a> RarEntry<'a> {
    pub(crate) fn file(name: &'a str, data: &'a [u8]) -> Self {
        Self { name, data, host: 3, attributes: 0o100_644, directory: false, declared: None }
    }
}

/// A RAR 4 archive of stored entries.
pub(crate) fn rar4(entries: &[RarEntry<'_>]) -> Vec<u8> {
    let small = |n: usize| u32::try_from(n).expect("small");
    let mut out = b"Rar!\x1a\x07\x00".to_vec();
    out.extend(block(&[0x73, 0, 0, 13, 0, 0, 0, 0, 0, 0, 0]));
    for e in entries {
        let flags: u16 = 0x8000 | if e.directory { 0x00E0 } else { 0 };
        let name = e.name.as_bytes();
        let mut header = vec![0x74];
        header.extend(flags.to_le_bytes());
        header.extend(u16::try_from(32 + name.len()).expect("short").to_le_bytes());
        header.extend(small(e.data.len()).to_le_bytes());
        header.extend(e.declared.unwrap_or(small(e.data.len())).to_le_bytes());
        header.push(e.host);
        header.extend(crc32(e.data).to_le_bytes());
        header.extend(0x5A21_0000u32.to_le_bytes());
        header.push(20);
        header.push(0x30);
        header.extend(u16::try_from(name.len()).expect("short").to_le_bytes());
        header.extend(e.attributes.to_le_bytes());
        header.extend(name);
        out.extend(block(&header));
        out.extend(e.data);
    }
    out.extend(block(&[0x7B, 0x00, 0x40, 7, 0]));
    out
}

/// A 7z archive of `(name, data)` entries, each changed by `edit` before it is written.
pub(crate) fn sevenz(entries: &[(&str, &[u8])], edit: impl Fn(&mut sevenz_rust2::ArchiveEntry)) -> Vec<u8> {
    let mut w = sevenz_rust2::ArchiveWriter::new(std::io::Cursor::new(Vec::new())).expect("a writer");
    for (name, data) in entries {
        let mut e = sevenz_rust2::ArchiveEntry::new_file(name);
        edit(&mut e);
        w.push_archive_entry(e, Some(*data)).expect("an entry");
    }
    w.finish().expect("written").into_inner()
}

/// The archive `bytes` saved as `name` in a scratch folder and unpacked into its `unpacked/`.
fn stage(s: &Scratch, name: &str, bytes: &[u8]) -> Result<PathBuf, OpError> {
    let path = s.write(name, bytes);
    unpack(&path, &s.path().join("unpacked"), &|| false)
}

/// Every file under `dir`, by its path from it with `/`, sorted.
fn files(dir: &Path) -> Vec<String> {
    let mut found: Vec<String> = build_base::fsx::files_under(dir)
        .unwrap_or_default()
        .into_iter()
        .map(|p| p.to_string_lossy().replace('\\', "/"))
        .collect();
    found.sort();
    found
}

/// Nothing was written in the scratch folder but the archive and the unpack's own folder.
fn contained(s: &Scratch, archive: &str) {
    for e in std::fs::read_dir(s.path()).unwrap().flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        assert!(name == archive || name == "unpacked", "{name} written outside");
    }
    assert!(files(&s.path().join("unpacked")).is_empty(), "a refused archive left files");
}

fn failed(r: &Result<PathBuf, OpError>) -> bool {
    matches!(r, Err(e) if e.code == "failed")
}

#[test]
fn an_archive_is_known_by_its_bytes_not_its_name() {
    assert_eq!(Format::of_bytes(b"PK\x03\x04rest"), Some(Format::Zip));
    assert_eq!(Format::of_bytes(&rar4(&[])), Some(Format::Rar));
    assert_eq!(Format::of_bytes(&sevenz(&[], |_| {})), Some(Format::SevenZ));
    assert_eq!(Format::of_bytes(b"MZ\x90\x00"), None);
    let s = Scratch::new("unpack-kind");
    // (a RAR named .zip is a RAR; a text file named .7z is no archive)
    let r = stage(&s, "mod.zip", &rar4(&[RarEntry::file("Sprint/romfs/a.bin", b"data")]));
    assert_eq!(files(&r.expect("unpacked")), ["Sprint/romfs/a.bin"]);
    let r = stage(&s, "mod.7z", b"not an archive");
    assert!(failed(&r), "{r:?}");
}

#[test]
fn a_rar_and_a_7z_unpack_their_files_and_leave_out_a_file_managers() {
    for (name, bytes) in [
        (
            "mod.rar",
            rar4(&[
                RarEntry::file("Sprint/romfs/a.bin", b"data"),
                RarEntry::file("__MACOSX/Sprint/._a.bin", b"junk"),
                RarEntry::file("Sprint/Thumbs.db", b"junk"),
            ]),
        ),
        (
            "mod.7z",
            sevenz(
                &[("Sprint/romfs/a.bin", b"data"), ("__MACOSX/Sprint/._a.bin", b"junk"), ("Sprint/.DS_Store", b"j")],
                |_| {},
            ),
        ),
    ] {
        let s = Scratch::new("unpack-good");
        let dir = stage(&s, name, &bytes).unwrap_or_else(|e| panic!("{name}: {}", e.text));
        assert_eq!(files(&dir), ["Sprint/romfs/a.bin"], "{name}");
        assert_eq!(std::fs::read(dir.join("Sprint/romfs/a.bin")).unwrap(), b"data");
    }
}

#[test]
fn a_rar_that_escapes_links_or_repeats_a_name_is_refused() {
    for name in ["../escape/romfs/a.bin", "/abs/romfs/a.bin", "C:/romfs/a.bin", "a/../../b"] {
        let s = Scratch::new("unpack-rar-escape");
        let r = stage(&s, "mod.rar", &rar4(&[RarEntry::file(name, b"data")]));
        assert!(failed(&r), "{name}: {r:?}");
        contained(&s, "mod.rar");
    }
    // (a Unix link, and a device)
    for kind in [0o120_777, 0o020_644] {
        let s = Scratch::new("unpack-rar-link");
        let e = RarEntry { attributes: kind, ..RarEntry::file("Sprint/romfs/link", b"/etc/passwd") };
        let r = stage(&s, "mod.rar", &rar4(&[e]));
        assert!(failed(&r), "{kind:o}: {r:?}");
        contained(&s, "mod.rar");
    }
    // (two names that are one file on Windows or macOS)
    let s = Scratch::new("unpack-rar-case");
    let r = stage(
        &s,
        "mod.rar",
        &rar4(&[RarEntry::file("Sprint/romfs/A.bin", b"one"), RarEntry::file("Sprint/romfs/a.bin", b"two")]),
    );
    assert!(failed(&r), "{r:?}");
    contained(&s, "mod.rar");
    // (a Windows-made archive keeps its own attributes; a folder's entry is a folder)
    let s = Scratch::new("unpack-rar-windows");
    let win = RarEntry { host: 2, attributes: 0x20, ..RarEntry::file("Sprint/romfs/a.bin", b"data") };
    assert!(stage(&s, "mod.rar", &rar4(&[win])).is_ok());
    let s = Scratch::new("unpack-rar-folder");
    let folder = RarEntry { directory: true, attributes: 0o040_755, ..RarEntry::file("Sprint/romfs", b"") };
    let r = stage(&s, "mod.rar", &rar4(&[folder, RarEntry::file("Sprint/romfs/a.bin", b"data")]));
    assert_eq!(files(&r.expect("unpacked")), ["Sprint/romfs/a.bin"]);
}

#[test]
fn a_rar_larger_than_the_disk_or_its_declared_sizes_is_refused() {
    // (five entries each declaring 4 GiB, holding 4 bytes)
    let names: Vec<String> = (0..5).map(|n| format!("Sprint/romfs/{n}.bin")).collect();
    let entries: Vec<RarEntry> =
        names.iter().map(|n| RarEntry { declared: Some(u32::MAX - 1), ..RarEntry::file(n, b"data") }).collect();
    // (a disk with a few bytes free: refused for want of room, before any file is made)
    let s = Scratch::new("unpack-rar-room");
    FREE.with(|f| f.set(Some(1024)));
    let r = stage(&s, "mod.rar", &rar4(&entries));
    FREE.with(|f| f.set(None));
    assert!(matches!(&r, Err(e) if e.code == "no_space"), "{r:?}");
    contained(&s, "mod.rar");
    // (room enough: refused, before anything is written, for an entry past a mod's file's size)
    let s = Scratch::new("unpack-rar-cap");
    FREE.with(|f| f.set(Some(u64::MAX)));
    let r = stage(&s, "mod.rar", &rar4(&entries));
    FREE.with(|f| f.set(None));
    assert!(matches!(&r, Err(e) if e.code == "failed" && e.text.contains("larger than a mod's file")), "{r:?}");
    contained(&s, "mod.rar");
    // (and when an entry is not its declared size)
    let small: Vec<RarEntry> =
        names.iter().map(|n| RarEntry { declared: Some(1000), ..RarEntry::file(n, b"data") }).collect();
    let s = Scratch::new("unpack-rar-size");
    let r = stage(&s, "mod.rar", &rar4(&small));
    assert!(failed(&r), "{r:?}");
    contained(&s, "mod.rar");
}

#[test]
fn a_7z_file_past_a_mods_file_size_is_refused_before_it_is_written() {
    let big = vec![0u8; usize::try_from(super::FILE_LIMIT).unwrap() + 1];
    let s = Scratch::new("unpack-7z-cap");
    let r = stage(&s, "mod.7z", &sevenz(&[("Sprint/romfs/big.bin", &big)], |_| {}));
    assert!(matches!(&r, Err(e) if e.code == "failed" && e.text.contains("larger than a mod's file")), "{r:?}");
    contained(&s, "mod.7z");
}

#[test]
fn a_folder_spelled_two_ways_is_refused_in_every_format() {
    // (`HUD/mod.toml` and `hud/a.png`: one folder on Windows, two on Linux)
    let entries: [(&str, &[u8]); 2] = [("HUD/mod.toml", b"id"), ("hud/assets/icon.png", b"png")];
    let zip = crate::zip::make(entries.iter().copied()).expect("a zip");
    let rar = rar4(&[RarEntry::file(entries[0].0, entries[0].1), RarEntry::file(entries[1].0, entries[1].1)]);
    for (name, bytes) in [("mod.7z", sevenz(&entries, |_| {})), ("mod.rar", rar), ("mod.zip", zip)] {
        let s = Scratch::new("unpack-spelled");
        let r = stage(&s, name, &bytes);
        assert!(failed(&r), "{name}: {r:?}");
        contained(&s, name);
    }
}

#[test]
fn a_7z_that_escapes_links_or_repeats_a_name_is_refused() {
    for name in ["../escape/romfs/a.bin", "/abs/romfs/a.bin", "C:/romfs/a.bin"] {
        let s = Scratch::new("unpack-7z-escape");
        let r = stage(&s, "mod.7z", &sevenz(&[(name, b"data")], |_| {}));
        assert!(failed(&r), "{name}: {r:?}");
        contained(&s, "mod.7z");
    }
    // (a Unix link in the high bits, and a Windows reparse point)
    for attributes in [0x8000 | (0o120_777 << 16), 0x400] {
        let s = Scratch::new("unpack-7z-link");
        let archive = sevenz(&[("Sprint/romfs/link", b"/etc/passwd")], |e| {
            e.has_windows_attributes = true;
            e.windows_attributes = attributes;
        });
        let r = stage(&s, "mod.7z", &archive);
        assert!(failed(&r), "{attributes:x}: {r:?}");
        contained(&s, "mod.7z");
    }
    let s = Scratch::new("unpack-7z-case");
    let r = stage(&s, "mod.7z", &sevenz(&[("Sprint/romfs/A.bin", b"one"), ("Sprint/romfs/a.bin", b"two")], |_| {}));
    assert!(failed(&r), "{r:?}");
    contained(&s, "mod.7z");
}

#[test]
fn an_archive_of_more_entries_than_a_mod_may_have_is_refused() {
    let names: Vec<String> = (0..=ENTRIES).map(|n| format!("Sprint/romfs/{n}")).collect();
    let s = Scratch::new("unpack-7z-many");
    let entries: Vec<(&str, &[u8])> = names.iter().map(|n| (n.as_str(), &b""[..])).collect();
    let r = stage(&s, "mod.7z", &sevenz(&entries, |_| {}));
    assert!(failed(&r), "{r:?}");
    contained(&s, "mod.7z");
    let s = Scratch::new("unpack-rar-many");
    let entries: Vec<RarEntry> = names.iter().map(|n| RarEntry::file(n, b"")).collect();
    let r = stage(&s, "mod.rar", &rar4(&entries));
    assert!(failed(&r), "{r:?}");
    contained(&s, "mod.rar");
}

#[test]
fn a_zip_that_escapes_is_refused_by_the_games_reader() {
    let s = Scratch::new("unpack-zip");
    let good = crate::zip::make([("Sprint/romfs/a.bin", &b"data"[..])].into_iter()).expect("a zip");
    let dir = stage(&s, "mod.zip", &good).expect("unpacked");
    assert_eq!(files(&dir), ["Sprint/romfs/a.bin"]);
    let s = Scratch::new("unpack-zip-escape");
    let evil = crate::zip::make([("../escape.bin", &b"data"[..])].into_iter());
    if let Ok(evil) = evil {
        let r = stage(&s, "mod.zip", &evil);
        assert!(failed(&r), "{r:?}");
        assert!(!s.path().join("escape.bin").exists());
    }
}

#[test]
fn a_cancel_stops_an_unpack_and_leaves_nothing() {
    let s = Scratch::new("unpack-cancel");
    let path = s.write("mod.7z", sevenz(&[("Sprint/romfs/a.bin", b"data")], |_| {}));
    let r = unpack(&path, &s.path().join("unpacked"), &|| true);
    assert!(matches!(&r, Err(e) if e.code == "cancelled"), "{r:?}");
    contained(&s, "mod.7z");
}

#[test]
fn a_cancel_while_a_large_entry_is_written_stops_it_in_every_format() {
    // (cancelled once the entry is being written: after the checks before it, part way through its bytes)
    let data = vec![7u8; 512 << 10];
    let zip = crate::zip::make([("Sprint/romfs/a.bin", data.as_slice())].into_iter()).expect("a zip");
    let rar = rar4(&[RarEntry::file("Sprint/romfs/a.bin", &data)]);
    for (name, bytes) in
        [("mod.zip", zip), ("mod.rar", rar), ("mod.7z", sevenz(&[("Sprint/romfs/a.bin", &data)], |_| {}))]
    {
        let s = Scratch::new("unpack-cancel-late");
        let path = s.write(name, bytes);
        let asked = std::cell::Cell::new(0u32);
        // (the entry's own check is the first ask: the writes' come after it)
        let cancelled = || {
            asked.set(asked.get() + 1);
            asked.get() > 2
        };
        let r = unpack(&path, &s.path().join("unpacked"), &cancelled);
        assert!(matches!(&r, Err(e) if e.code == "cancelled"), "{name}: {r:?}");
        assert!(asked.get() > 2, "{name}: stopped part way");
        contained(&s, name);
    }
}

#[test]
fn an_entrys_name_in_an_error_has_its_hidden_characters_escaped() {
    let s = Scratch::new("unpack-shown");
    let r = stage(&s, "mod.7z", &sevenz(&[("Sprint/\u{202E}a.bin", b"one"), ("Sprint/\u{202E}A.bin", b"two")], |_| {}));
    let e = r.expect_err("refused");
    assert!(e.text.contains("\\u{202e}") && !e.text.contains('\u{202E}'), "{}", e.text);
}

/// A 7z number: one byte under 0x80, else 0xFF and eight bytes.
fn number(n: u64) -> Vec<u8> {
    if n < 0x80 {
        vec![u8::try_from(n).expect("small")]
    } else {
        let mut out = vec![0xFF];
        out.extend(n.to_le_bytes());
        out
    }
}

/// A 7z made by hand: its start header, `packed` (its streams) and `header`, each CRC right.
fn sevenz_raw(packed: &[u8], header: &[u8]) -> Vec<u8> {
    let mut start = b"7z\xbc\xaf\x27\x1c\x00\x04".to_vec();
    let mut next = (packed.len() as u64).to_le_bytes().to_vec();
    next.extend((header.len() as u64).to_le_bytes());
    next.extend(crc32(header).to_le_bytes());
    start.extend(crc32(&next).to_le_bytes());
    start.extend(next);
    start.extend(packed);
    start.extend(header);
    start
}

/// Streams info of one stored folder (7z's Copy method): `packed` bytes in the archive, `unpacked` bytes out of it;
/// `sub`: with substreams info (one stream), which a file's header has and a packed header's has not.
fn stored_streams(packed: u64, unpacked: u64, sub: bool) -> Vec<u8> {
    let mut out = vec![0x06, 0x00, 0x01, 0x09];
    out.extend(number(packed));
    out.extend([0x00, 0x07, 0x0B, 0x01, 0x00, 0x01, 0x01, 0x00, 0x0C]);
    out.extend(number(unpacked));
    out.push(0x00);
    if sub {
        out.extend([0x08, 0x00]);
    }
    out.push(0x00);
    out
}

/// A plain 7z header of one file, `name`, the one stored folder of `packed` bytes said to unpack to `unpacked`.
fn stored_header(name: &str, packed: u64, unpacked: u64) -> Vec<u8> {
    let mut names = vec![0x00];
    for unit in name.encode_utf16().chain([0]) {
        names.extend(unit.to_le_bytes());
    }
    let mut out = vec![0x01, 0x04];
    out.extend(stored_streams(packed, unpacked, true));
    out.extend([0x05, 0x01, 0x11]);
    out.extend(number(names.len() as u64));
    out.extend(names);
    out.extend([0x00, 0x00]);
    out
}

#[test]
fn a_7z_header_of_more_files_than_a_mod_may_have_is_refused_before_its_reader_makes_room_for_them() {
    // (a plain header that says 2^40 files: what the reader would make room for, were the header that long)
    let mut plain = vec![0x01, 0x05];
    plain.extend(number(1 << 40));
    plain.extend([0u8; 16]);
    // (a stored header that unpacks to 2 MB saying 2 million files: the reader would make room for every one before
    // its first name, some 200 MB)
    let mut inner = vec![0x01, 0x05];
    inner.extend(number(2_000_000));
    inner.resize(2 << 20, 0);
    let mut encoded = vec![0x17];
    encoded.extend(stored_streams(inner.len() as u64, inner.len() as u64, false));
    // (a header the 7z writer packs, LZMA as 7-Zip's, of more entries than a mod may have)
    let many: Vec<String> = (0..=ENTRIES).map(|n| format!("Sprint/romfs/{n}")).collect();
    let many: Vec<(&str, &[u8])> = many.iter().map(|n| (n.as_str(), &b""[..])).collect();
    let lzma = sevenz(&many, |_| {});
    assert_eq!(lzma[32 + usize::try_from(u64::from_le_bytes(lzma[12..20].try_into().unwrap())).unwrap()], 0x17);
    for (what, bytes) in [("plain", sevenz_raw(&[], &plain)), ("stored", sevenz_raw(&inner, &encoded)), ("lzma", lzma)]
    {
        // (refused by the count, not by the reader after it has made room)
        let counted = super::sevenz_counts::check(
            &mut std::io::Cursor::new(&bytes),
            u64::try_from(ENTRIES).unwrap(),
            super::SEVENZ_MEMORY_KB,
        );
        assert!(matches!(counted, Err(super::sevenz_counts::Refused::TooMany)), "{what}");
        let s = Scratch::new("unpack-7z-count");
        let r = stage(&s, "mod.7z", &bytes);
        let more = format!("more than {ENTRIES} entries");
        assert!(matches!(&r, Err(e) if e.code == "failed" && e.text.contains(&more)), "{what}: {r:?}");
        contained(&s, "mod.7z");
    }
    // (a header the 7z writer packs, as 7-Zip does, is unpacked for its count and the archive read as before)
    let names: Vec<String> = (0..200).map(|n| format!("Sprint/romfs/a_long_folder_name/file_{n}.bin")).collect();
    let entries: Vec<(&str, &[u8])> = names.iter().map(|n| (n.as_str(), &b"data"[..])).collect();
    let bytes = sevenz(&entries, |_| {});
    let at = 32 + usize::try_from(u64::from_le_bytes(bytes[12..20].try_into().unwrap())).unwrap();
    assert_eq!(bytes[at], 0x17, "the writer packed its header");
    let s = Scratch::new("unpack-7z-packed");
    assert_eq!(files(&stage(&s, "mod.7z", &bytes).expect("unpacked")).len(), 200);
}

#[test]
fn a_7z_entry_that_is_not_its_declared_size_is_refused() {
    // (a stored folder of 4 bytes said to unpack to 8)
    let s = Scratch::new("unpack-7z-size");
    let r = stage(&s, "mod.7z", &sevenz_raw(b"data", &stored_header("Sprint/romfs/a.bin", 4, 8)));
    assert!(failed(&r), "{r:?}");
    contained(&s, "mod.7z");
    // (and the same archive with its sizes right unpacks)
    let s = Scratch::new("unpack-7z-stored");
    let dir = stage(&s, "mod.7z", &sevenz_raw(b"data", &stored_header("Sprint/romfs/a.bin", 4, 4))).expect("unpacked");
    assert_eq!(std::fs::read(dir.join("Sprint/romfs/a.bin")).unwrap(), b"data");
}

#[test]
fn a_zip_and_a_7z_larger_than_the_disk_are_refused_before_anything_is_written() {
    let data = [7u8; 64];
    let zip = crate::zip::make([("Sprint/romfs/a.bin", &data[..])].into_iter()).expect("a zip");
    for (name, bytes) in [("mod.zip", zip), ("mod.7z", sevenz(&[("Sprint/romfs/a.bin", &data)], |_| {}))] {
        let s = Scratch::new("unpack-room");
        FREE.with(|f| f.set(Some(10)));
        let r = stage(&s, name, &bytes);
        FREE.with(|f| f.set(None));
        assert!(matches!(&r, Err(e) if e.code == "no_space"), "{name}: {r:?}");
        contained(&s, name);
    }
}

/// The same archive in each format: a ZIP, a RAR and a 7z of `entries`.
fn every_format(entries: &[(&str, &[u8])]) -> [(&'static str, Vec<u8>); 3] {
    let rar: Vec<RarEntry> = entries.iter().map(|(n, d)| RarEntry::file(n, d)).collect();
    [
        ("mod.zip", crate::zip::make(entries.iter().copied()).expect("a zip")),
        ("mod.rar", rar4(&rar)),
        ("mod.7z", sevenz(entries, |_| {})),
    ]
}

#[test]
fn a_name_with_a_combining_mark_is_refused_in_every_format() {
    // (é as one character is a name; e and a combining acute is the same name in another normal form, which one disk
    // takes as the first and another as a second file)
    for (name, bytes) in every_format(&[("Sprint/romfs/caf\u{e9}.bin", b"one")]) {
        let s = Scratch::new("unpack-nfc");
        let dir = stage(&s, name, &bytes).unwrap_or_else(|e| panic!("{name}: {}", e.text));
        assert_eq!(files(&dir), ["Sprint/romfs/caf\u{e9}.bin"], "{name}");
    }
    for (name, bytes) in every_format(&[("Sprint/romfs/cafe\u{301}.bin", b"two")]) {
        let s = Scratch::new("unpack-nfd");
        let r = stage(&s, name, &bytes);
        assert!(matches!(&r, Err(e) if e.code == "failed" && e.text.contains("combining")), "{name}: {r:?}");
        contained(&s, name);
    }
}

#[test]
fn an_archive_holds_a_mods_package_but_no_other_archive_in_every_format() {
    // (GameBanana's hud.zip: hud.lsmod and a readme)
    let package = crate::zip::make([("mod.toml", &b"id = 'hud'"[..])].into_iter()).expect("a package");
    let entries: [(&str, &[u8]); 2] = [("hud/hud.lsmod", &package), ("hud/readme.txt", b"read me")];
    for (name, bytes) in every_format(&entries) {
        let s = Scratch::new("unpack-package");
        let dir = stage(&s, name, &bytes).unwrap_or_else(|e| panic!("{name}: {}", e.text));
        assert_eq!(files(&dir), ["hud/hud.lsmod", "hud/readme.txt"], "{name}");
        assert_eq!(std::fs::read(dir.join("hud/hud.lsmod")).unwrap(), package, "{name}");
    }
    for (name, bytes) in every_format(&[("hud/inner.zip", b"PK\x03\x04")]) {
        let s = Scratch::new("unpack-nested");
        let r = stage(&s, name, &bytes);
        assert!(failed(&r), "{name}: {r:?}");
        contained(&s, name);
    }
}

#[test]
fn a_name_written_with_windows_separators_unpacks_into_its_folders_in_every_format() {
    // (a mod zipped by Windows PowerShell 5.1's Compress-Archive or an old zipper: '\' between the parts)
    for (name, bytes) in every_format(&[("Sprint\\assets\\icon.png", b"png"), ("Sprint\\mod.toml", b"id")]) {
        let s = Scratch::new("unpack-backslash");
        let dir = stage(&s, name, &bytes).unwrap_or_else(|e| panic!("{name}: {}", e.text));
        assert_eq!(files(&dir), ["Sprint/assets/icon.png", "Sprint/mod.toml"], "{name}");
        assert_eq!(std::fs::read(dir.join("Sprint/assets/icon.png")).unwrap(), b"png", "{name}");
    }
    // (a ZIP's folder entries end with the separator too)
    let s = Scratch::new("unpack-backslash-folders");
    let entries: [(&str, &[u8]); 3] =
        [("Sprint\\", b""), ("Sprint\\assets\\", b""), ("Sprint\\assets\\icon.png", b"png")];
    let zip = crate::zip::make(entries.iter().copied()).expect("a zip");
    let dir = stage(&s, "mod.zip", &zip).unwrap_or_else(|e| panic!("{}", e.text));
    assert_eq!(files(&dir), ["Sprint/assets/icon.png"]);
    assert!(dir.join("Sprint/assets").is_dir());
}

#[test]
fn a_name_that_leaves_its_folder_with_windows_separators_is_refused_in_every_format() {
    let names = ["..\\evil.bin", "Sprint\\..\\..\\evil.bin", "C:\\evil.bin", "\\evil.bin", "\\\\host\\share\\evil.bin"];
    for evil in names {
        for (name, bytes) in every_format(&[(evil, b"x")]) {
            let s = Scratch::new("unpack-backslash-escape");
            let r = stage(&s, name, &bytes);
            assert!(failed(&r), "{evil} in {name}: {r:?}");
            contained(&s, name);
        }
    }
}
