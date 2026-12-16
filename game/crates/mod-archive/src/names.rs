//! The rules an entry's name must keep, and the case-folded key two entries must not share.
//!
//! A name becomes a path on the player's disk, on Windows, Linux or macOS, so it is refused when any of those would
//! read it as something else: a drive, a stream, a device, a short name, another name in another normal form, a name
//! that differs from another only by case. See `mod.rs` for the whole list.

use super::{ArchiveError, Limits, MAX_PART};

/// A combining mark, a conjoining Hangul jamo or an invisible character: a name that holds one could be the same name
/// in another normal form (NFC and NFD of "é", of a Hangul syllable), which a file system may or may not take as one.
/// Refused rather than normalised: there is no normalisation table here.
fn combining(v: u32) -> bool {
    matches!(v,
        0x0300..=0x036F | 0x0483..=0x0489 | 0x0591..=0x05BD | 0x0610..=0x061A | 0x064B..=0x065F
        | 0x1100..=0x11FF | 0x1AB0..=0x1AFF | 0x1DC0..=0x1DFF | 0x200B..=0x200F | 0x202A..=0x202E
        | 0x2060..=0x2064 | 0x20D0..=0x20FF | 0x3099..=0x309A | 0xA960..=0xA97F | 0xD7B0..=0xD7FF
        | 0xFE00..=0xFE0F | 0xFE20..=0xFE2F | 0xFEFF | 0xE0100..=0xE01EF)
        || ((0x0E31..=0x0E3A).contains(&v) && v != 0x0E32 && v != 0x0E33)
}

/// Simple case folding for the scripts mod names are written in: ASCII, Latin-1, Latin Extended-A, Greek, Cyrillic and
/// full-width Latin. Other letters are compared as they are (narrower than NTFS's and APFS's folding: see `mod.rs`).
pub(super) fn fold(v: u32) -> u32 {
    if (u32::from(b'A')..=u32::from(b'Z')).contains(&v) {
        return v + 32;
    }
    if v < 0x80 {
        return v;
    }
    if (0xC0..=0xDE).contains(&v) && v != 0xD7 {
        return v + 32;
    }
    if (0x100..=0x17F).contains(&v) {
        return match v {
            0x130 => u32::from(b'i'),
            0x131 | 0x138 | 0x149 => v,
            0x178 => 0xFF,
            0x17F => u32::from(b's'),
            // (these two runs pair an odd capital with the even small letter after it)
            0x139..=0x148 | 0x179..=0x17E => {
                if v & 1 == 1 {
                    v + 1
                } else {
                    v
                }
            }
            _ => {
                if v & 1 == 1 {
                    v
                } else {
                    v + 1
                }
            }
        };
    }
    if (0x391..=0x3A9).contains(&v) && v != 0x3A2 {
        return v + 32;
    }
    if v == 0x3C2 {
        return 0x3C3; // (final sigma)
    }
    if (0x386..=0x38F).contains(&v) {
        const TONOS: [u32; 10] = [0x3AC, 0, 0x3AD, 0x3AE, 0x3AF, 0, 0x3CC, 0, 0x3CD, 0x3CE];
        let t = TONOS[(v - 0x386) as usize];
        return if t == 0 { v } else { t };
    }
    if (0x410..=0x42F).contains(&v) {
        return v + 32;
    }
    if (0x400..=0x40F).contains(&v) {
        return v + 80;
    }
    if (0x460..=0x4FF).contains(&v) && !(0x482..=0x489).contains(&v) {
        if v == 0x4C0 {
            return 0x4CF;
        }
        if (0x4C1..=0x4CE).contains(&v) {
            return if v & 1 == 1 { v + 1 } else { v };
        }
        return if v & 1 == 1 { v } else { v + 1 };
    }
    if (0xFF21..=0xFF3A).contains(&v) {
        return v + 32;
    }
    v
}

/// Whether `p`, ASCII letters upper-cased, is `word`.
fn ascii_upper_eq(p: &[u8], word: &str) -> bool {
    p.len() == word.len() && p.iter().zip(word.bytes()).all(|(&c, w)| c.to_ascii_uppercase() == w)
}

/// A part that Windows takes as a device: CON, PRN, AUX, NUL, COM0-9, LPT0-9 (and with ¹ ² ³), CONIN$ and CONOUT$,
/// with any extension and with spaces before it.
fn device_name(part: &[u8]) -> bool {
    let mut stem = part.iter().position(|&c| c == b'.').unwrap_or(part.len());
    while stem > 0 && part[stem - 1] == b' ' {
        stem -= 1;
    }
    let s = &part[..stem];
    if ["CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"].iter().any(|w| ascii_upper_eq(s, w)) {
        return true;
    }
    if stem >= 4 && (ascii_upper_eq(&part[..3], "COM") || ascii_upper_eq(&part[..3], "LPT")) {
        let d = &part[3..];
        if stem == 4 && d[0].is_ascii_digit() {
            return true;
        }
        if stem == 5 && d[0] == 0xC2 && matches!(d[1], 0xB9 | 0xB2 | 0xB3) {
            return true;
        }
    }
    false
}

/// A part whose stem (before its last dot) ends with '~' and digits: what Windows makes a long name's 8.3 short name
/// (PROGRA~1). On a volume with short names, such an entry can be another entry's file under its second name.
fn short_name(part: &[u8]) -> bool {
    let stem = part.iter().rposition(|&c| c == b'.').unwrap_or(part.len());
    let mut d = stem;
    while d > 0 && part[d - 1].is_ascii_digit() {
        d -= 1;
    }
    d < stem && d > 0 && part[d - 1] == b'~'
}

/// An archive's name, by its extension (the last part of the name), any case.
pub(super) fn archive_name(part: &[u8]) -> bool {
    const TAILS: [&str; 17] = [
        ".zip", ".lsmod", ".7z", ".rar", ".tar", ".tgz", ".tbz", ".tbz2", ".txz", ".tzst", ".tar.gz", ".tar.bz2",
        ".tar.xz", ".tar.zst", ".tar.lz", ".jar", ".cab",
    ];
    TAILS.iter().any(|t| part.len() >= t.len() && part[part.len() - t.len()..].eq_ignore_ascii_case(t.as_bytes()))
}

/// A mod's package the limits take as an entry: a .lsmodpack's `mods/*.lsmod`, or any `.lsmod` (`packages`).
pub(super) fn bundled(name: &str, lim: &Limits) -> bool {
    (lim.mod_pack && name.strip_prefix("mods/").is_some_and(|p| !p.contains('/') && p.ends_with(".lsmod")))
        || (lim.packages && name.len() > 6 && name.as_bytes()[name.len() - 6..].eq_ignore_ascii_case(b".lsmod"))
}

/// What [`check_path`] found of a name it takes.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct Checked {
    /// The name ends with '/'.
    pub folder: bool,
    /// The name (without a folder's '/') with case folded: what two entries must not share.
    pub key: String,
}

/// `name` (UTF-8 already checked) as an entry's path, or why it is refused.
pub(super) fn check_path(name: &str, lim: &Limits) -> Result<Checked, ArchiveError> {
    let raw = name.as_bytes();
    if raw.is_empty() {
        return Err(ArchiveError::NoName);
    }
    if raw.len() > lim.max_name as usize {
        return Err(ArchiveError::NameTooLong { max: lim.max_name });
    }
    let folder = raw[raw.len() - 1] == b'/';
    let shown = if folder { &name[..name.len() - 1] } else { name };
    if shown.is_empty() {
        return Err(ArchiveError::NamedSlash);
    }
    let n = || shown.to_owned();
    if shown.starts_with('/') {
        return Err(ArchiveError::Absolute { name: n() });
    }
    let mut key = String::with_capacity(shown.len());
    let parts: Vec<&str> = shown.split('/').collect();
    for (i, part) in parts.iter().enumerate() {
        let p = part.as_bytes();
        if p.is_empty() {
            return Err(ArchiveError::EmptyPart { name: n() });
        }
        if *part == "." || *part == ".." {
            return Err(ArchiveError::DotPart { name: n() });
        }
        if p.len() > MAX_PART {
            return Err(ArchiveError::PartTooLong { max: MAX_PART, name: n() });
        }
        if matches!(p[p.len() - 1], b'.' | b' ') {
            return Err(ArchiveError::TrailingDot { name: n() });
        }
        if device_name(p) {
            return Err(ArchiveError::DeviceName { name: n() });
        }
        if short_name(p) {
            return Err(ArchiveError::ShortName { name: n() });
        }
        for c in part.chars() {
            let v = c as u32;
            if v < 0x20 || v == 0x7F || (0x80..0xA0).contains(&v) {
                return Err(ArchiveError::ControlInName);
            }
            match c {
                '\\' => return Err(ArchiveError::Backslash { name: n() }),
                ':' => return Err(ArchiveError::Colon { name: n() }),
                '<' | '>' | '"' | '|' | '?' | '*' => return Err(ArchiveError::WindowsChar { name: n() }),
                _ => {}
            }
            if combining(v) {
                return Err(ArchiveError::Combining { name: n() });
            }
            key.push(char::from_u32(fold(v)).unwrap_or(c));
        }
        if i + 1 == parts.len() {
            if !folder && archive_name(p) && !bundled(name, lim) {
                return Err(ArchiveError::Nested { name: n() });
            }
        } else {
            key.push('/');
        }
    }
    Ok(Checked { folder, key })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn check(name: &str) -> Result<Checked, ArchiveError> {
        check_path(name, &Limits::default())
    }

    #[test]
    fn takes_plain_names_and_folds_case() {
        let c = check("RomFS/Äb/Ωx.TXT").unwrap();
        assert!(!c.folder);
        assert_eq!(c.key, "romfs/äb/ωx.txt");
        let f = check("romfs/").unwrap();
        assert!(f.folder);
        assert_eq!(f.key, "romfs");
        assert_eq!(fold(0x178), 0xFF);
        assert_eq!(fold(0x139), 0x13A);
        assert_eq!(fold(0x100), 0x101);
        assert_eq!(fold(0x401), 0x451);
        assert_eq!(fold(0xFF21), 0xFF41);
    }

    #[test]
    fn refuses_each_rule() {
        use ArchiveError as E;
        type Is = fn(&ArchiveError) -> bool;
        let cases: &[(&str, Is)] = &[
            ("", |e| matches!(e, E::NoName)),
            ("/", |e| matches!(e, E::NamedSlash)),
            ("/abs", |e| matches!(e, E::Absolute { .. })),
            ("a//b", |e| matches!(e, E::EmptyPart { .. })),
            ("a/../b", |e| matches!(e, E::DotPart { .. })),
            ("a./b", |e| matches!(e, E::TrailingDot { .. })),
            ("a /b", |e| matches!(e, E::TrailingDot { .. })),
            ("con.txt", |e| matches!(e, E::DeviceName { .. })),
            ("Lpt1", |e| matches!(e, E::DeviceName { .. })),
            ("COM\u{b9}.x", |e| matches!(e, E::DeviceName { .. })),
            ("PROGRA~1", |e| matches!(e, E::ShortName { .. })),
            ("a~12.txt", |e| matches!(e, E::ShortName { .. })),
            ("a\u{1}b", |e| matches!(e, E::ControlInName)),
            ("a\\b", |e| matches!(e, E::Backslash { .. })),
            ("c:x", |e| matches!(e, E::Colon { .. })),
            ("a?b", |e| matches!(e, E::WindowsChar { .. })),
            ("e\u{301}", |e| matches!(e, E::Combining { .. })),
            ("inner.ZIP", |e| matches!(e, E::Nested { .. })),
            ("x.tar.gz", |e| matches!(e, E::Nested { .. })),
        ];
        for (name, is) in cases {
            assert!(is(&check(name).unwrap_err()), "{name:?}");
        }
        assert!(matches!(check(&"a".repeat(256)), Err(E::PartTooLong { .. })));
        let lim = Limits { max_name: 4, ..Limits::default() };
        assert!(matches!(check_path("abcde", &lim), Err(E::NameTooLong { .. })));
        // (a folder named like an archive is no archive)
        assert!(check("x.zip/").is_ok());
        // (not a device: a longer stem, a digit after LPT in a longer name)
        assert!(check("console.txt").is_ok());
        assert!(check("lpt10").is_ok());
        assert!(check("a~b").is_ok());
    }
}
