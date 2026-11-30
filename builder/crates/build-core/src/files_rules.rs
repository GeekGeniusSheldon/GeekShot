//! The Windows file service's rules (the game's file requests, type 13 on the files' connection; the game's client is
//! game/crates/longshot-game/src/builder_link/files.rs), the builder's (first a port of the C header the old broker had,
//! plain and tested on every system): a request's framing, the roots the confined game may reach and what it may do in each, and the
//! checks on a path before and after it is opened (docs/dev/reference/sandbox.md, "Windows"). The opening itself, as the
//! player, a folder at a time and never through a link, is Windows' ([`crate::sandbox_windows`]).
//!
//! A request (a `FILE` frame's payload, little-endian), exactly [`HEAD`] bytes then the paths: `u8 op`, `u8 0`,
//! `u16 0`, `u32 access` (CreateFileW's; RENAME: 1 to replace), `u32 share`, `u32 disp` (1..5), `u32 flags`, `u16` the
//! path's bytes, `u16` path2's (RENAME's target; 0 otherwise), then the paths (UTF-8, absolute, no NUL).

use crate::sandbox_windows::{Access, path_norm};

/// The replies' results (game/game.h `GAME_BUILDER_OK`, `GAME_BUILDER_E_*`; builder_link's slots.rs `result`).
pub mod result {
    /// Done.
    pub const OK: i32 = 0;
    /// The request broke the form: the connection is dropped.
    pub const FRAME: i32 = 1;
    /// Not allowed.
    pub const POLICY: i32 = 2;
    /// Nothing there.
    pub const NONE: i32 = 3;
    /// A limit reached.
    pub const BUSY: i32 = 4;
    /// Tried, and it failed.
    pub const FAILED: i32 = 5;
}

/// The ops.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Op {
    /// CreateFileW: a handle.
    Open = 1,
    /// GetFileAttributesExW.
    Stat = 2,
    /// CreateDirectoryW.
    Mkdir = 3,
    /// DeleteFileW: a file, never a folder.
    Delete = 4,
    /// RemoveDirectoryW: an empty folder.
    Rmdir = 5,
    /// MoveFileExW within the roots.
    Rename = 6,
    /// A folder's handle, to list it only.
    List = 7,
}

/// A request's head.
pub const HEAD: usize = 24;
/// A path's UTF-8 bytes at most.
pub const PATH_BYTES: usize = 4096;
/// A path in the plan's form at most (`SBXW_PATH_MAX`).
const PATH_MAX: usize = 1024;

/// A request.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Req {
    /// Its op (1..7).
    pub op: u8,
    /// CreateFileW's access (RENAME: 1 to replace).
    pub access: u32,
    /// The share mode.
    pub share: u32,
    /// The disposition.
    pub disp: u32,
    /// The flags and attributes.
    pub flags: u32,
    /// The path.
    pub path: String,
    /// RENAME's target.
    pub path2: String,
}

fn le16(p: &[u8]) -> usize {
    usize::from(u16::from_le_bytes([p[0], p[1]]))
}
fn le32(p: &[u8]) -> u32 {
    u32::from_le_bytes([p[0], p[1], p[2], p[3]])
}

impl Req {
    /// The request's bytes: `None` when a path is too long.
    #[must_use]
    pub fn put(&self) -> Option<Vec<u8>> {
        let (a, b) = (self.path.len(), self.path2.len());
        if a > PATH_BYTES || b > PATH_BYTES || HEAD + a + b > crate::frame::PAYLOAD_MAX {
            return None;
        }
        let mut out = vec![0u8; HEAD];
        out[0] = self.op;
        out[4..8].copy_from_slice(&self.access.to_le_bytes());
        out[8..12].copy_from_slice(&self.share.to_le_bytes());
        out[12..16].copy_from_slice(&self.disp.to_le_bytes());
        out[16..20].copy_from_slice(&self.flags.to_le_bytes());
        out[20..22].copy_from_slice(&(a as u16).to_le_bytes());
        out[22..24].copy_from_slice(&(b as u16).to_le_bytes());
        out.extend_from_slice(self.path.as_bytes());
        out.extend_from_slice(self.path2.as_bytes());
        Some(out)
    }

    /// A payload as a request: `None` when it breaks the form (an unknown op, a reserved byte set,
    /// lengths that are not what came, an empty path, a NUL, a second path where the op takes none or none where RENAME
    /// needs one, not UTF-8).
    #[must_use]
    pub fn parse(p: &[u8]) -> Option<Req> {
        if p.len() < HEAD || p[1] != 0 || p[2] != 0 || p[3] != 0 {
            return None;
        }
        let op = p[0];
        if !(1..=7).contains(&op) {
            return None;
        }
        let (a, b) = (le16(&p[20..]), le16(&p[22..]));
        if a == 0 || a > PATH_BYTES || b > PATH_BYTES || HEAD + a + b != p.len() {
            return None;
        }
        if (op == Op::Rename as u8) != (b != 0) || p[HEAD..].contains(&0) {
            return None;
        }
        Some(Req {
            op,
            access: le32(&p[4..]),
            share: le32(&p[8..]),
            disp: le32(&p[12..]),
            flags: le32(&p[16..]),
            path: String::from_utf8(p[HEAD..HEAD + a].to_vec()).ok()?,
            path2: String::from_utf8(p[HEAD + a..].to_vec()).ok()?,
        })
    }
}

fn fold(c: u8) -> u8 {
    c.to_ascii_uppercase()
}

/// Whether a path's part is a DOS device's name (CON, NUL, COM1, LPT1, CONIN$, ... with any extension; the superscript
/// digits Windows takes too).
#[must_use]
pub fn device_name(part: &[u8]) -> bool {
    let mut stem = part.iter().position(|&c| c == b'.').unwrap_or(part.len());
    while stem > 0 && part[stem - 1] == b' ' {
        stem -= 1;
    }
    let s = &part[..stem];
    for n in ["CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"] {
        if s.len() == n.len() && s.iter().zip(n.bytes()).all(|(&a, b)| fold(a) == b) {
            return true;
        }
    }
    if !(4..=5).contains(&s.len()) {
        return false;
    }
    let (a, b, c) = (fold(s[0]), fold(s[1]), fold(s[2]));
    if !((a == b'C' && b == b'O' && c == b'M') || (a == b'L' && b == b'P' && c == b'T')) {
        return false;
    }
    if s.len() == 4 {
        return s[3].is_ascii_digit();
    }
    s[3] == 0xc2 && matches!(s[4], 0xb9 | 0xb2 | 0xb3)
}

/// `p` in the service's form: the plan's (a drive's whole path), or a share's `\\server\share\...`;
/// never a device's name, a `\\.\` path or a `\\?\` one but a drive's or a UNC's.
#[must_use]
pub fn norm(p: &str) -> Option<String> {
    if let Some(rest) = p.strip_prefix(r"\\?\UNC\").or_else(|| p.strip_prefix("//?/UNC/")) {
        if rest.len() + 2 >= PATH_MAX + 2 {
            return None;
        }
        return norm(&format!(r"\\{rest}"));
    }
    if p.starts_with(r"\\.\") || p.starts_with("//./") {
        return None;
    }
    let b = p.as_bytes();
    let unc = b.len() > 2 && matches!(b[0], b'\\' | b'/') && matches!(b[1], b'\\' | b'/') && b[2] != b'?';
    let out = if unc {
        if b.len() >= PATH_MAX {
            return None;
        }
        // (the server's and share's names checked a byte at a time; `seen` ends with the last separator kept)
        let mut seen = String::from(r"\\");
        let mut parts = 0;
        let mut i = 2;
        while i < b.len() {
            let c = if b[i] == b'/' { b'\\' } else { b[i] };
            if c < 0x20 || matches!(c, b'"' | b'<' | b'>' | b'|' | b'*' | b'?' | b':') {
                return None;
            }
            if c == b'\\' {
                if seen.ends_with('\\') {
                    i += 1;
                    continue;
                }
                parts += 1;
                if parts == 2 {
                    break;
                }
            }
            seen.push(if c == b'\\' { '\\' } else { 'x' });
            i += 1;
        }
        // (the names as they came, UTF-8 kept whole, their doubled separators made one)
        let head: String =
            String::from_utf8(p.as_bytes()[..i].iter().map(|&c| if c == b'/' { b'\\' } else { c }).collect()).ok()?;
        let mut out = collapse(&head);
        if out.len() < 5 || parts < 1 {
            return None;
        }
        while out.len() > 2 && out.ends_with('\\') {
            out.pop();
        }
        if !out[2..].contains('\\') {
            return None;
        }
        let rest = if i < b.len() { &p[i + 1..] } else { "" };
        let nrest = path_norm(&format!(r"X:\{rest}"))?;
        if out.len() + nrest.len() - 2 + 1 > PATH_MAX {
            return None;
        }
        if nrest.len() > 3 {
            out.push_str(&nrest[2..]);
        }
        out
    } else {
        path_norm(p)?
    };
    let start = if unc { 2 } else { 3 };
    if out.len() > start && out[start..].split('\\').any(|s| !s.is_empty() && device_name(s.as_bytes())) {
        return None;
    }
    Some(out)
}

/// A share's head with its doubled separators made one (the two leading ones kept).
fn collapse(s: &str) -> String {
    let mut out = String::from(r"\\");
    for c in s[2..].chars() {
        if c == '\\' && out.ends_with('\\') {
            continue;
        }
        out.push(c);
    }
    out
}

/// A path GetFinalPathNameByHandleW gave (`\\?\C:\...`, `\\?\UNC\...`) in the service's form.
#[must_use]
pub fn final_form(p: &str) -> Option<String> {
    if !p.starts_with(r"\\?\") {
        return None;
    }
    norm(p)
}

/// Whether `a` (in the service's form) is `b` or under it; a share's root holds what is below it. Only ASCII letters are
/// folded: NTFS folds others too (`É`, `é`), so a name that differs from a root's in a non-ASCII letter's case is not
/// under it. That fails closed (a refusal, never a wider grant); docs/dev/reference/sandbox.md, "Windows".
#[must_use]
pub fn under(a: &str, b: &str) -> bool {
    let (a, b) = (a.as_bytes(), b.as_bytes());
    if a.len() < b.len() || !a.iter().zip(b).all(|(&x, &y)| fold(x) == fold(y)) {
        return false;
    }
    a.len() == b.len() || a[b.len()] == b'\\' || (b.len() == 3 && b[1] == b':' && b[2] == b'\\')
}

/// A path's parent's length: 0 for a root with no parent.
#[must_use]
pub fn parent_len(norm: &str) -> usize {
    match norm.rfind('\\') {
        None => 0,
        Some(2) if norm.as_bytes()[1] == b':' => 3,
        Some(k) => k,
    }
}

/// One root: its path, the path as it was found (links followed), and what it allows.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Root {
    /// In the service's form.
    pub path: String,
    /// Its real path (GetFinalPathNameByHandleW's), for the check after an open.
    pub real: String,
    /// What it allows.
    pub access: Access,
}

/// The roots, at most this many.
pub const ROOTS_MAX: usize = 48;

/// The roots the confined game may reach.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Roots(pub Vec<Root>);

impl Roots {
    /// A root added: never a drive's root; `false` when refused.
    pub fn add(&mut self, path: &str, real: Option<&str>, access: Access) -> bool {
        if self.0.len() >= ROOTS_MAX {
            return false;
        }
        let (Some(p), Some(r)) = (norm(path), norm(real.unwrap_or(path))) else { return false };
        if p.len() <= 3 {
            return false;
        }
        self.0.push(Root { path: p, real: r, access });
        true
    }

    /// The root a normalised path is in: the longest that holds it.
    #[must_use]
    pub fn of(&self, norm: &str) -> Option<usize> {
        let mut best: Option<(usize, usize)> = None;
        for (i, r) in self.0.iter().enumerate() {
            let holds =
                if r.access.is_file() { under(norm, &r.path) && under(&r.path, norm) } else { under(norm, &r.path) };
            if holds && best.is_none_or(|(_, n)| r.path.len() > n) {
                best = Some((i, r.path.len()));
            }
        }
        best.map(|(i, _)| i)
    }
}

/// What an open of a read root may ask.
pub const READ_SET: u32 = 0x0012_0089;
/// What an open of a write root may ask.
pub const WRITE_SET: u32 = 0x0013_019f;
/// A folder's handle given.
pub const DIR_SET: u32 = 0x0010_0081;
/// DELETE.
pub const ACCESS_DELETE: u32 = 0x0001_0000;
/// The plain attributes passed on.
pub const ATTRS_OK: u32 = 0x0000_01a7;
/// The flags passed on.
pub const FLAGS_OK: u32 = 0xfe20_0000;
/// FILE_FLAG_DELETE_ON_CLOSE.
pub const DELETE_ON_CLOSE: u32 = 0x0400_0000;

/// GENERIC_* made the file's own bits; `None` when the request asks for what is never given.
#[must_use]
pub fn access_map(a: u32) -> Option<u32> {
    if a & (0x1000_0000 | 0x0200_0000 | 0x0100_0000 | 0x0004_0000 | 0x0008_0000) != 0 {
        return None;
    }
    let mut m = a & 0x0000_ffff & !0x20;
    m |= a & 0x001f_0000 & !0x000c_0000;
    if a & 0x8000_0000 != 0 {
        m |= 0x0012_0089;
    }
    if a & 0x4000_0000 != 0 {
        m |= 0x0012_0116;
    }
    if a & 0x2000_0000 != 0 {
        m |= 0x0012_0080;
    }
    if m & !WRITE_SET != 0 {
        return None;
    }
    Some(m | 0x0010_0000)
}

/// Why a request is not done (`POLICY`: the game's ERROR_ACCESS_DENIED; `FRAME`: one no Windows call
/// makes).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Refused {
    /// Outside what the roots allow.
    Policy,
    /// Not a request Windows makes.
    Frame,
}

/// The decision on a request.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Decision {
    /// The path in the service's form, its root.
    pub norm: String,
    /// Its root.
    pub root: usize,
    /// RENAME's target in the service's form, and its root.
    pub to: Option<(String, usize)>,
    /// What an OPEN's handle carries.
    pub access: u32,
}

/// The decision on a parsed request.
pub fn decide(rs: &Roots, q: &Req) -> Result<Decision, Refused> {
    let n = norm(&q.path).ok_or(Refused::Policy)?;
    let root = rs.of(&n).ok_or(Refused::Policy)?;
    let r = &rs.0[root];
    let writes = r.access == Access::Write;
    let file_rw = r.access == Access::FileWrite;
    let is_root = under(&r.path, &n);
    let ok = |access| Ok(Decision { norm: n.clone(), root, to: None, access });
    match q.op {
        1 => {
            let m = access_map(q.access).ok_or(Refused::Frame)?;
            if !(1..=5).contains(&q.disp) || q.share & !7 != 0 {
                return Err(Refused::Frame);
            }
            if q.flags & 0xffff & !ATTRS_OK != 0 || q.flags & 0xffff_0000 & !FLAGS_OK != 0 {
                return Err(Refused::Frame);
            }
            let changes = m & !READ_SET != 0 || q.disp != 3 || q.flags & DELETE_ON_CLOSE != 0;
            if changes && !writes && !file_rw {
                return Err(Refused::Policy);
            }
            if file_rw && (m & ACCESS_DELETE != 0 || q.flags & DELETE_ON_CLOSE != 0) {
                return Err(Refused::Policy);
            }
            if writes && is_root && (m & ACCESS_DELETE != 0 || q.flags & DELETE_ON_CLOSE != 0 || q.disp == 1) {
                return Err(Refused::Policy);
            }
            ok(m)
        }
        2 | 7 => ok(0),
        3..=5 => {
            if writes && !is_root {
                ok(0)
            } else {
                Err(Refused::Policy)
            }
        }
        6 => {
            if q.access > 1 || !writes || is_root {
                return Err(Refused::Policy);
            }
            let n2 = norm(&q.path2).ok_or(Refused::Policy)?;
            let root2 = rs.of(&n2).ok_or(Refused::Policy)?;
            if rs.0[root2].access != Access::Write || under(&rs.0[root2].path, &n2) {
                return Err(Refused::Policy);
            }
            Ok(Decision { norm: n, root, to: Some((n2, root2)), access: 0 })
        }
        _ => Err(Refused::Frame),
    }
}

/// The check after the open: what was opened (its final path, in the service's form) is under its root's real path,
/// and a file root's is that file.
#[must_use]
pub fn final_ok(r: &Root, final_norm: &str) -> bool {
    if final_norm.is_empty() {
        return false;
    }
    if r.access.is_file() {
        under(final_norm, &r.real) && under(&r.real, final_norm)
    } else {
        under(final_norm, &r.real)
    }
}

/// A token bucket of requests: [`BURST`] at once, [`PER_S`] more a second.
#[derive(Clone, Copy, Debug, Default)]
pub struct Rate {
    tokens: f64,
    at_ms: u64,
    started: bool,
}
/// Requests at once.
pub const BURST: f64 = 4096.0;
/// Requests a second.
pub const PER_S: f64 = 2000.0;

impl Rate {
    /// One request taken at `now_ms`: `false` past the rate.
    pub fn take(&mut self, now_ms: u64) -> bool {
        if !self.started {
            *self = Rate { tokens: BURST, at_ms: now_ms, started: true };
        }
        if now_ms > self.at_ms {
            self.tokens = (self.tokens + (now_ms - self.at_ms) as f64 * (PER_S / 1000.0)).min(BURST);
            self.at_ms = now_ms;
        }
        if self.tokens < 1.0 {
            return false;
        }
        self.tokens -= 1.0;
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_request_parses_back_and_a_broken_one_does_not() {
        let q = Req {
            op: 6,
            access: 1,
            share: 0,
            disp: 0,
            flags: 0,
            path: r"C:\G\cache\a.tmp".into(),
            path2: r"C:\G\cache\a".into(),
        };
        let b = q.put().unwrap();
        assert_eq!(Req::parse(&b), Some(q.clone()));
        assert!(Req::parse(&b[..HEAD - 1]).is_none() && Req::parse(&b[..b.len() - 1]).is_none());
        let mut bad = b.clone();
        bad[1] = 1;
        assert!(Req::parse(&bad).is_none(), "a reserved byte");
        let mut bad = b.clone();
        bad[0] = 8;
        assert!(Req::parse(&bad).is_none(), "an op past the last");
        let open = Req { op: 1, path2: r"C:\x".into(), ..q.clone() };
        assert!(Req::parse(&open.put().unwrap()).is_none(), "a second path on an open");
        let mut nul = Req { op: 1, path2: String::new(), ..q }.put().unwrap();
        nul[HEAD + 2] = 0;
        assert!(Req::parse(&nul).is_none(), "a NUL in the path");
    }

    #[test]
    fn paths_take_the_services_form() {
        assert_eq!(norm("c:/Games//Longshot/").as_deref(), Some(r"C:\Games\Longshot"));
        assert_eq!(norm(r"\\?\D:\x\y").as_deref(), Some(r"D:\x\y"));
        assert_eq!(norm(r"\\nas\games\Longshot\save").as_deref(), Some(r"\\nas\games\Longshot\save"));
        assert_eq!(norm("//nas/games/").as_deref(), Some(r"\\nas\games"));
        assert_eq!(norm(r"\\?\UNC\nas\games\a").as_deref(), Some(r"\\nas\games\a"));
        for bad in [
            r"\\nas",
            r"\\nas\",
            r"games\x",
            r"\games\x",
            "C:games",
            r"C:\G\cache\..\image.bin",
            r"C:\G\..",
            r"\\nas\games\..\other",
            r"C:\G\.\x",
            r"C:\G\cache\a.bin:evil",
            r"C:\G\cache.",
            r"C:\G\cache \x",
            r"C:\G\CON",
            r"C:\G\cache\nul.txt",
            r"C:\G\com1",
            r"\\.\C:\x",
            r"\\.\pipe\longshot",
            r"C:\G\*",
            r"C:\G\a?b",
        ] {
            assert_eq!(norm(bad), None, "{bad}");
        }
        assert_eq!(norm(r"C:\G\console").as_deref(), Some(r"C:\G\console"));
        assert_eq!(norm(r"C:\G\com10").as_deref(), Some(r"C:\G\com10"));
        assert_eq!(final_form(r"\\?\C:\Games\Longshot\cache\a").as_deref(), Some(r"C:\Games\Longshot\cache\a"));
        assert_eq!(final_form(r"\\?\UNC\nas\games\a").as_deref(), Some(r"\\nas\games\a"));
        assert!(final_form(r"C:\x").is_none());
        assert!(
            under(r"C:\Games\a", r"C:\games") && under(r"C:\Games", r"C:\Games") && !under(r"C:\Gamesx", r"C:\Games")
        );
        assert_eq!((parent_len(r"C:\a\b"), parent_len(r"C:\a"), parent_len(r"\\n\s\x")), (4, 3, 5));
    }

    fn roots() -> Roots {
        let mut rs = Roots::default();
        assert!(!rs.add(r"C:\", None, Access::Read), "a drive's root never a root");
        assert!(rs.add(r"D:\Games\Longshot", Some(r"E:\Real\Longshot"), Access::Read));
        assert!(rs.add(r"D:\Games\Longshot\cache", Some(r"E:\Real\Longshot\cache"), Access::Write));
        assert!(rs.add(r"D:\Users\p\list", None, Access::FileRead));
        assert!(rs.add(r"D:\Users\p\settings.toml", None, Access::FileWrite));
        rs
    }

    #[test]
    fn the_roots_and_what_each_allows() {
        let rs = roots();
        assert_eq!(rs.of(r"D:\Games\Longshot\cache\a.bin"), Some(1), "the most specific root");
        assert_eq!(rs.of(r"D:\Games\Longshot\image.bin"), Some(0));
        assert_eq!(rs.of(r"D:\Users\p\settings.toml"), Some(3), "a file root");
        assert_eq!(rs.of(r"D:\Users\p\list\x"), None, "not what a listed folder holds");
        assert_eq!(rs.of(r"D:\Games\Longshotx\a"), None, "a sibling with the root's prefix");
        let q = |op, access, disp, flags, p: &str| Req {
            op,
            access,
            share: 7,
            disp,
            flags,
            path: p.into(),
            path2: String::new(),
        };
        let (gr, gw) = (0x8000_0000u32, 0x4000_0000u32);
        let img = r"D:\Games\Longshot\image.bin";
        let cache = r"D:\Games\Longshot\cache\a.bin";
        assert_eq!(decide(&rs, &q(1, gr, 3, 0, img)).map(|d| d.access), Ok(0x0012_0089));
        assert_eq!(decide(&rs, &q(1, gr | gw, 3, 0, img)), Err(Refused::Policy), "write the game folder: no");
        assert_eq!(decide(&rs, &q(1, gr, 3, DELETE_ON_CLOSE, img)), Err(Refused::Policy));
        assert_eq!(decide(&rs, &q(1, gr | gw, 2, 0x80, cache)).map(|d| d.access), Ok(0x0012_019f));
        assert_eq!(decide(&rs, &q(1, 0x1000_0000, 3, 0, cache)), Err(Refused::Frame), "GENERIC_ALL");
        assert_eq!(decide(&rs, &q(4, 0, 0, 0, cache)).map(|d| d.root), Ok(1));
        assert_eq!(decide(&rs, &q(5, 0, 0, 0, r"D:\Games\Longshot\cache")), Err(Refused::Policy), "never the root");
        assert_eq!(decide(&rs, &q(1, ACCESS_DELETE, 3, 0, r"D:\Users\p\settings.toml")), Err(Refused::Policy));
        let mut ren = q(6, 1, 0, 0, cache);
        ren.path2 = r"D:\Games\Longshot\cache\b.bin".into();
        assert!(decide(&rs, &ren).is_ok());
        ren.path2 = r"D:\Games\Longshot\b.bin".into();
        assert_eq!(decide(&rs, &ren), Err(Refused::Policy), "out of the written root");
        assert!(final_ok(&rs.0[1], r"E:\Real\Longshot\cache\a.bin"));
        assert!(!final_ok(&rs.0[1], r"E:\Elsewhere\a.bin") && !final_ok(&rs.0[1], r"D:\Games\Longshot\cache\a.bin"));
        assert!(
            final_ok(&rs.0[3], r"D:\Users\p\settings.toml")
                && !final_ok(&rs.0[3], r"D:\Users\p\x")
                && !final_ok(&rs.0[3], "")
        );
    }

    #[test]
    fn the_rate_lets_a_burst_through_then_refills() {
        let mut r = Rate::default();
        assert!((0..4096).all(|_| r.take(1000)));
        assert!(!r.take(1000));
        assert!(r.take(1001) && r.take(1001) && !r.take(1001));
    }

    /// The vectors of the C rules' test (tests/test_broker_files.py, gone with host/broker_files.h): the forms, roots
    /// and ops the tests above leave out.
    #[test]
    fn the_c_rules_vectors() {
        for bad in [
            r"C:\G\cache\a.bin::$DATA",
            r"\\nas\games\a:b",
            r"C:\G\Lpt9.log",
            r"C:\G\AUX .log",
            r"C:\G\conin$",
            "C:\\G\\COM\u{b9}",
            "//./PhysicalDrive0",
            r#"C:\G\a"b"#,
            r"C:\G\a|b",
        ] {
            assert_eq!(norm(bad), None, "{bad}");
        }
        assert_eq!(norm(r"C:\G\nully.txt").as_deref(), Some(r"C:\G\nully.txt"));
        assert_eq!(norm(r"C:\G\COM").as_deref(), Some(r"C:\G\COM"));
        assert!(final_form(r"\\?\Volume{1234}\x").is_none());
        assert!(!under(r"C:\Game", r"C:\Games") && under(r"\\nas\games\a", r"\\NAS\Games"));
        assert!(!under(r"\\nas\games2", r"\\nas\games"));

        let mut rs = Roots::default();
        assert!(rs.add(r"D:\Games\Longshot", Some(r"E:\Real\Longshot"), Access::Read));
        assert!(rs.add(r"D:\Games\Longshot\cache", Some(r"E:\Real\Longshot\cache"), Access::Write));
        assert!(rs.add(r"C:\Users\p\AppData\Roaming\Longshot", None, Access::FileRead));
        assert!(rs.add(r"C:\Users\p\AppData\Roaming\Longshot\save", None, Access::Write));
        assert!(rs.add(r"D:\Games\Longshot\language.txt", Some(r"E:\Real\Longshot\language.txt"), Access::FileWrite));
        assert!(rs.add(r"\\nas\saves\p", None, Access::Write));
        assert!(!rs.add(r"D:\G\..\x", None, Access::Read), "a bad root");
        assert_eq!(rs.of(r"C:\Users\p\AppData\Roaming\Longshot"), Some(2), "a folder listed");
        assert_eq!(rs.of(r"\\nas\saves\p\a.sav"), Some(5), "a share's root");
        assert!(final_ok(&rs.0[4], r"E:\Real\Longshot\language.txt"));
        assert!(!final_ok(&rs.0[4], r"E:\Real\Longshot\language.txt2"));

        let (gr, gw) = (0x8000_0000u32, 0x4000_0000u32);
        let q = |op: u8, access: u32, disp: u32, flags: u32, a: &str, b: &str| Req {
            op,
            access,
            share: 7,
            disp,
            flags,
            path: a.into(),
            path2: b.into(),
        };
        let d = |op, access, disp, flags, a: &str, b: &str| decide(&rs, &q(op, access, disp, flags, a, b));
        let (img, cache, lang) =
            (r"D:\Games\Longshot\image.bin", r"D:\Games\Longshot\cache\p.bin", r"D:\Games\Longshot\language.txt");
        let new = r"D:\Games\Longshot\new.txt";
        assert_eq!(d(1, gr, 2, 0, new, "").err(), Some(Refused::Policy), "create in the game folder");
        assert_eq!(d(1, gr, 4, 0, new, "").err(), Some(Refused::Policy));
        assert_eq!(d(1, ACCESS_DELETE, 3, 0, img, "").err(), Some(Refused::Policy), "DELETE in the game folder");
        assert!(
            d(1, gw | ACCESS_DELETE, 1, DELETE_ON_CLOSE | 0x100, cache, "").is_ok(),
            "delete-on-close in the cache"
        );
        assert_eq!(d(1, ACCESS_DELETE, 3, 0x0200_0000, r"D:\Games\Longshot\cache", "").err(), Some(Refused::Policy));
        assert!(d(1, gr | gw, 4, 0, lang, "").is_ok() && d(1, gw, 5, 0, lang, "").is_ok(), "language.txt in place");
        assert_eq!(d(1, gw | ACCESS_DELETE, 3, 0, lang, "").err(), Some(Refused::Policy));
        assert_eq!(d(4, 0, 0, 0, lang, "").err(), Some(Refused::Policy));
        for a in [0x4_0000u32, 0x8_0000, 0x0100_0000, 0x0200_0000, 0x1000_0000] {
            assert_eq!(d(1, a, 3, 0, cache, "").err(), Some(Refused::Frame), "{a:#x}");
        }
        assert!(d(1, 0x21, 3, 0, img, "").is_ok_and(|x| x.access & 0x20 == 0), "FILE_EXECUTE dropped");
        assert!(d(1, 0x2000_0000, 3, 0, img, "").is_ok_and(|x| x.access & 0x20 == 0));
        assert_eq!(d(1, gr, 0, 0, img, "").err(), Some(Refused::Frame), "a disposition out of range");
        assert_eq!(d(1, gr, 6, 0, img, "").err(), Some(Refused::Frame));
        for f in [0x0010_0000u32, 0x0100_0000, 0x8] {
            assert_eq!(d(1, gr, 3, f, img, "").err(), Some(Refused::Frame), "an unknown flag {f:#x}");
        }
        assert!(d(1, gr, 3, 0x0200_0000 | 0x0020_0000 | 0x0800_0000 | 0x80, img, "").is_ok(), "CRT's and Rust's flags");
        let mut share = q(1, gr, 3, 0, img, "");
        share.share = 8;
        assert_eq!(decide(&rs, &share).err(), Some(Refused::Frame), "an unknown share bit");
        assert_eq!(d(1, gr, 3, 0, r"C:\Windows\win.ini", "").err(), Some(Refused::Policy), "outside every root");
        assert_eq!(d(2, 0, 0, 0, r"C:\Users\p\Documents\x", "").err(), Some(Refused::Policy));
        assert_eq!(d(1, gr, 3, 0, r"D:\Games\Longshot\cache\..\..\..\Windows", "").err(), Some(Refused::Policy));
        assert_eq!(d(1, gr | gw, 2, 0, r"D:\Games\Longshot\cache\a:s", "").err(), Some(Refused::Policy));
        assert!(d(2, 0, 0, 0, img, "").is_ok() && d(7, 0, 0, 0, r"D:\Games\Longshot", "").is_ok());
        assert!(d(7, 0, 0, 0, r"C:\Users\p\AppData\Roaming\Longshot", "").is_ok(), "a folder listed");
        assert!(d(3, 0, 0, 0, r"D:\Games\Longshot\cache\sub", "").is_ok(), "mkdir in a write root");
        assert_eq!(d(3, 0, 0, 0, r"D:\Games\Longshot\sub", "").err(), Some(Refused::Policy));
        assert_eq!(d(3, 0, 0, 0, r"C:\Users\p\AppData\Roaming\Longshot\launcher", "").err(), Some(Refused::Policy));
        assert!(d(4, 0, 0, 0, cache, "").is_ok());
        assert_eq!(d(5, 0, 0, 0, r"D:\Games\Longshot\cache", "").err(), Some(Refused::Policy));
        assert_eq!(d(4, 0, 0, 0, img, "").err(), Some(Refused::Policy));
        assert!(d(6, 1, 0, 0, r"D:\Games\Longshot\cache\a.tmp", cache).is_ok(), "rename within write roots");
        assert!(d(6, 0, 0, 0, cache, r"C:\Users\p\AppData\Roaming\Longshot\save\x").is_ok());
        for to in [img, r"C:\Windows\x", lang, r"D:\Games\Longshot\cache"] {
            assert_eq!(d(6, 1, 0, 0, cache, to).err(), Some(Refused::Policy), "rename onto {to}");
        }
        assert_eq!(d(6, 1, 0, 0, img, cache).err(), Some(Refused::Policy), "rename out of a read root");
        assert_eq!(
            d(6, 1, 0, 0, r"D:\Games\Longshot\cache", r"D:\Games\Longshot\cache\x").err(),
            Some(Refused::Policy)
        );
        assert_eq!(
            d(6, 2, 0, 0, r"D:\Games\Longshot\cache\a.tmp", cache).err(),
            Some(Refused::Policy),
            "a flag past 1"
        );

        let mut r = Rate::default();
        assert!((0..4096).all(|_| r.take(1000)) && !r.take(1000));
        assert!(!r.take(10), "time going back refills nothing");
        assert_eq!((0..10000).filter(|_| r.take(1_000_000)).count(), 4096, "never past the burst");
    }
}
