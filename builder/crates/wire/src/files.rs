//! The file service's requests (build_core::files_rules serves them, the game's builder_link::files asks):
//!
//! ```text
//! u8 op, u8 0, u8 0, u8 0
//! u32 args[4]      the system's own: Windows [access, share, disp, flags], POSIX [flags, mode, 0, 0]
//! u16 path length, u16 second path's length (RENAME's target; 0 for any other op)
//! the path's bytes, then the second's (no NUL)
//! ```

/// A request's head.
pub const HEAD: usize = 24;
/// A path's bytes at most (`HOS_PATH_CAP`).
pub const PATH_BYTES: usize = 4096;

/// The ops (game/game.h `GAME_FILE_*`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Op {
    /// A file or a folder opened: a handle (Windows CreateFileW, POSIX `open`).
    Open = 1,
    /// What a path is (GetFileAttributesExW).
    Stat = 2,
    /// A folder made.
    Mkdir = 3,
    /// A file removed, never a folder.
    Delete = 4,
    /// An empty folder removed.
    Rmdir = 5,
    /// A rename within the roots (Windows access 1: MOVEFILE_REPLACE_EXISTING; Linux renameat2's flags).
    Rename = 6,
    /// A folder's handle, to list it only.
    List = 7,
}

impl Op {
    /// The op numbered `n`.
    #[must_use]
    pub fn of(n: u8) -> Option<Self> {
        [Self::Open, Self::Stat, Self::Mkdir, Self::Delete, Self::Rmdir, Self::Rename, Self::List]
            .into_iter()
            .find(|&o| o as u8 == n)
    }
}

/// A request's parts, its paths borrowed from its bytes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Parts<'a> {
    /// Its op.
    pub op: Op,
    /// The system's own four.
    pub args: [u32; 4],
    /// The path.
    pub path: &'a [u8],
    /// RENAME's target, empty for any other op.
    pub path2: &'a [u8],
}

/// A request's bytes put into `out` as they are, unchecked (`out` holds [`HEAD`] and both paths): their count.
pub fn put(out: &mut [u8], op: u8, args: [u32; 4], path: &[u8], path2: &[u8]) -> usize {
    let (a, b) = (path.len(), path2.len());
    let n = HEAD + a + b;
    out[..HEAD].fill(0);
    out[0] = op;
    for (i, v) in args.iter().enumerate() {
        out[4 + 4 * i..8 + 4 * i].copy_from_slice(&v.to_le_bytes());
    }
    out[20..22].copy_from_slice(&(a as u16).to_le_bytes());
    out[22..24].copy_from_slice(&(b as u16).to_le_bytes());
    out[HEAD..HEAD + a].copy_from_slice(path);
    out[HEAD + a..n].copy_from_slice(path2);
    n
}

/// A payload as a request: `None` when it breaks the form (an unknown op, a reserved byte set, lengths that are not
/// what came, an empty path, a NUL, a second path where the op takes none or none where RENAME needs one). The paths'
/// own form is the service's.
#[must_use]
pub fn parse(p: &[u8]) -> Option<Parts<'_>> {
    if p.len() < HEAD || p[1] != 0 || p[2] != 0 || p[3] != 0 {
        return None;
    }
    let op = Op::of(p[0])?;
    let le16 = |i: usize| usize::from(u16::from_le_bytes([p[i], p[i + 1]]));
    let le32 = |i: usize| u32::from_le_bytes([p[i], p[i + 1], p[i + 2], p[i + 3]]);
    let (a, b) = (le16(20), le16(22));
    if a == 0 || a > PATH_BYTES || b > PATH_BYTES || HEAD + a + b != p.len() {
        return None;
    }
    if (op == Op::Rename) != (b != 0) || p[HEAD..].contains(&0) {
        return None;
    }
    Some(Parts { op, args: [le32(4), le32(8), le32(12), le32(16)], path: &p[HEAD..HEAD + a], path2: &p[HEAD + a..] })
}
