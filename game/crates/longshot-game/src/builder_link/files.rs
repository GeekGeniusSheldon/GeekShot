//! (Windows) The confined game's files through the builder (docs/dev/reference/sandbox.md, "Windows"): a file of the
//! sandbox's roots that Windows refused the AppContainer is opened, listed, made, removed or renamed by the builder as
//! the player (build_core::files_windows, its rules build_core::files_rules), a handle duplicated into this process.
//! host/hos_file_windows.c asks ([`game_builder_file`]); reads and writes on the handle are the game's own.
//!
//! A request ([`super::slots::FILE`]'s payload, little-endian), exactly [`HEAD`] bytes then the paths: `u8 op`, `u8 0`,
//! `u16 0`, `u32 access` (CreateFileW's; RENAME: 1 to replace), `u32 share`, `u32 disp` (1..5), `u32 flags`, `u16` the
//! path's bytes, `u16` path2's (RENAME's target; 0 otherwise), then the paths (UTF-8, absolute, no NUL). Its reply's
//! data after the result: `u32` the Win32 error the game's call sets, then OPEN and LIST a `u64` handle's value, STAT
//! the attributes, three FILETIMEs and the size.
//!
//! One connection for the whole game ([`super::slots::GAME_BUILDER_FILES_SLOT`]), each request and its reply one
//! `TransactNamedPipe` under its lock (the C client's SRW lock, and no allocation: the buffers are the connection's).
//! One that dropped, or that sent a request the builder refused as malformed (it drops that connection), is made again
//! at most once a second.

/// The request's head.
pub const HEAD: usize = 24;
/// The most bytes of one path (`HOS_PATH_CAP`).
pub const PATH_BYTES: usize = 4096;
/// The file service's ops (build_core::files_rules::Op): CreateFileW, a handle.
pub const GAME_FILE_OPEN: u8 = 1;
/// GetFileAttributesExW: what it is.
pub const GAME_FILE_STAT: u8 = 2;
/// CreateDirectoryW.
pub const GAME_FILE_MKDIR: u8 = 3;
/// DeleteFileW: a file, never a folder.
pub const GAME_FILE_DELETE: u8 = 4;
/// RemoveDirectoryW: an empty folder.
pub const GAME_FILE_RMDIR: u8 = 5;
/// MoveFileExW within the roots (access 1: MOVEFILE_REPLACE_EXISTING).
pub const GAME_FILE_RENAME: u8 = 6;
/// A folder's handle, opened to list it only.
pub const GAME_FILE_LIST: u8 = 7;
/// The first op.
pub const OP_FIRST: u8 = GAME_FILE_OPEN;
/// The last op (LIST).
pub const OP_LAST: u8 = GAME_FILE_LIST;
/// RENAME, the one op with a second path.
pub const OP_RENAME: u8 = GAME_FILE_RENAME;

/// One request put into `out`: its bytes, `None` when an op is unknown, a path is empty or too long, RENAME has no
/// target (or another op has one), or it does not fit.
#[must_use]
#[allow(clippy::too_many_arguments)]
pub fn put_request(
    out: &mut [u8],
    op: u8,
    access: u32,
    share: u32,
    disp: u32,
    flags: u32,
    path: &[u8],
    path2: &[u8],
) -> Option<usize> {
    let (a, b) = (path.len(), path2.len());
    let n = HEAD + a + b;
    if !(OP_FIRST..=OP_LAST).contains(&op) || a == 0 || a > PATH_BYTES || b > PATH_BYTES || n > out.len() {
        return None;
    }
    if (op == OP_RENAME) != (b != 0) || path.contains(&0) || path2.contains(&0) {
        return None;
    }
    out[..HEAD].fill(0);
    out[0] = op;
    for (at, v) in [(4, access), (8, share), (12, disp), (16, flags)] {
        out[at..at + 4].copy_from_slice(&v.to_le_bytes());
    }
    out[20..22].copy_from_slice(&(a as u16).to_le_bytes());
    out[22..24].copy_from_slice(&(b as u16).to_le_bytes());
    out[HEAD..HEAD + a].copy_from_slice(path);
    out[HEAD + a..n].copy_from_slice(path2);
    Some(n)
}

/// Whether `name` matches a FindFirstFileExW `pattern`: `*` any run, `?` one character, by NTFS's ASCII case folding
/// (what the game's own patterns use: `*`, `*.json`).
#[must_use]
pub fn matches(pattern: &[u8], name: &[u8]) -> bool {
    match pattern.split_first() {
        None => name.is_empty(),
        Some((b'*', _)) => {
            let rest = pattern.iter().position(|&c| c != b'*').map_or(&[][..], |i| &pattern[i..]);
            rest.is_empty() || (0..name.len()).any(|i| matches(rest, &name[i..]))
        }
        Some((&p, rest)) => match name.split_first() {
            Some((&c, more)) if p == b'?' || p.eq_ignore_ascii_case(&c) => matches(rest, more),
            _ => false,
        },
    }
}

/// game/game.h `game_builder_file_match`: [`matches`] of two NUL-terminated strings, 1 or 0. Any thread.
///
/// # Safety
///
/// `pattern` and `name` are each null or a NUL-terminated string.
#[unsafe(no_mangle)]
#[allow(unsafe_code)]
pub unsafe extern "C" fn game_builder_file_match(
    pattern: *const core::ffi::c_char,
    name: *const core::ffi::c_char,
) -> core::ffi::c_int {
    if pattern.is_null() || name.is_null() {
        return 0;
    }
    // SAFETY: the caller's contract.
    let (p, n) = unsafe { (core::ffi::CStr::from_ptr(pattern), core::ffi::CStr::from_ptr(name)) };
    core::ffi::c_int::from(matches(p.to_bytes(), n.to_bytes()))
}

#[cfg(windows)]
mod client {
    use super::super::slots::{self, Conn, FILE, GAME_BUILDER_E_FRAME, GAME_BUILDER_FILES_SLOT};
    use std::sync::{Mutex, PoisonError};
    use std::time::{Duration, Instant};

    struct Files {
        conn: Conn,
        /// No new connection before this (one dropped a moment ago).
        retry: Option<Instant>,
    }
    static FILES: Mutex<Files> = Mutex::new(Files { conn: Conn::new(), retry: None });

    /// One request, its payload put by `fill` (its bytes, `None` for none sent), and the reply's data after the
    /// result copied into `out`: the result and the data's bytes; -1 no builder or no answer (or data past `out`).
    /// Any thread; requests take turns.
    pub fn ask(fill: impl FnOnce(&mut [u8]) -> Option<usize>, out: &mut [u8]) -> (i32, usize) {
        if !slots::has_pipes() {
            return (-1, 0);
        }
        let mut f = FILES.lock().unwrap_or_else(PoisonError::into_inner);
        let f = &mut *f;
        if !f.conn.is_open() && f.retry.is_none_or(|t| Instant::now() >= t) {
            let made = slots::slot_end(GAME_BUILDER_FILES_SLOT).is_some_and(|raw| {
                f.conn.adopt(raw);
                f.conn.hello(false, 3000).is_some()
            });
            if !made {
                f.conn.close();
                f.retry = Some(Instant::now() + Duration::from_secs(1));
            }
        }
        let Some(n) = fill(f.conn.payload_mut()) else { return (-1, 0) };
        let (mut r, mut got) = (-1, 0);
        if let Some((res, data)) = f.conn.transact(FILE, n)
            && let Some(to) = out.get_mut(..data.len())
        {
            to.copy_from_slice(data);
            (r, got) = (res, data.len());
        }
        // (no answer, or one that broke the form: the builder drops a connection that sent one, so this one is done)
        if (r < 0 || r == GAME_BUILDER_E_FRAME) && f.conn.is_open() {
            f.conn.close();
            f.retry = Some(Instant::now() + Duration::from_secs(1));
        }
        (r, got)
    }

    /// game/game.h `game_builder_file`: one request ([`super::put_request`]'s), its reply's data after the result in
    /// `out` (`*out_n` bytes): the result, -1 no builder or no answer (or data past `cap`). Any thread.
    ///
    /// # Safety
    ///
    /// `path` is a NUL-terminated string, `path2` null or one; `out` points at `cap` writable bytes (or is null with
    /// `cap` 0); `out_n` points at a writable size_t.
    #[unsafe(no_mangle)]
    #[allow(unsafe_code, clippy::too_many_arguments)]
    pub unsafe extern "C" fn game_builder_file(
        op: core::ffi::c_int,
        access: u32,
        share: u32,
        disp: u32,
        flags: u32,
        path: *const core::ffi::c_char,
        path2: *const core::ffi::c_char,
        out: *mut u8,
        cap: usize,
        out_n: *mut usize,
    ) -> core::ffi::c_int {
        if out_n.is_null() || path.is_null() || (out.is_null() && cap > 0) {
            return -1;
        }
        // SAFETY: the caller's contract: NUL-terminated strings (path2 may be null).
        let text = |p: *const core::ffi::c_char| {
            if p.is_null() { &[][..] } else { unsafe { core::ffi::CStr::from_ptr(p) }.to_bytes() }
        };
        let (path, path2) = (text(path), text(path2));
        let out: &mut [u8] = if cap == 0 {
            &mut []
        } else {
            // SAFETY: the caller's contract: cap writable bytes at out.
            unsafe { core::slice::from_raw_parts_mut(out, cap) }
        };
        let op = u8::try_from(op).unwrap_or(0);
        let (r, n) = ask(|b| super::put_request(b, op, access, share, disp, flags, path, path2), out);
        // SAFETY: the caller's contract.
        unsafe { *out_n = n };
        r
    }
}
#[cfg(windows)]
pub use client::ask;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_request_is_put_in_the_services_form() {
        let mut b = [0u8; 256];
        let n = put_request(&mut b, OP_RENAME, 1, 0, 0, 0, br"C:\G\cache\a.tmp", br"C:\G\cache\a").unwrap();
        assert_eq!(n, HEAD + 16 + 12);
        assert_eq!(&b[..4], &[6, 0, 0, 0]);
        assert_eq!(&b[4..8], &1u32.to_le_bytes());
        assert_eq!((&b[20..22], &b[22..24]), (&16u16.to_le_bytes()[..], &12u16.to_le_bytes()[..]));
        assert_eq!(&b[HEAD..n], br"C:\G\cache\a.tmpC:\G\cache\a");
        let n = put_request(&mut b, 1, 0x8000_0000, 7, 3, 0x80, br"C:\G\x", b"").unwrap();
        assert_eq!(
            (n, &b[8..12], &b[12..16], &b[16..20]),
            (HEAD + 6, &7u32.to_le_bytes()[..], &3u32.to_le_bytes()[..], &0x80u32.to_le_bytes()[..])
        );
        // (the builder's parse takes what this puts: build_core::files_rules::Req::parse, its own tests)
    }

    #[test]
    fn a_request_no_windows_call_makes_is_not_put() {
        let mut b = vec![0u8; HEAD + 2 * PATH_BYTES + 8];
        assert!(put_request(&mut b, 0, 0, 0, 3, 0, b"C:\\x", b"").is_none(), "op 0");
        assert!(put_request(&mut b, OP_LAST + 1, 0, 0, 3, 0, b"C:\\x", b"").is_none(), "an op past the last");
        assert!(put_request(&mut b, 1, 0, 0, 3, 0, b"", b"").is_none(), "an empty path");
        assert!(put_request(&mut b, 1, 0, 0, 3, 0, b"C:\\x", b"C:\\y").is_none(), "a second path on an open");
        assert!(put_request(&mut b, OP_RENAME, 0, 0, 0, 0, b"C:\\x", b"").is_none(), "a rename with no target");
        assert!(put_request(&mut b, 1, 0, 0, 3, 0, b"C:\\a\0b", b"").is_none(), "a NUL in the path");
        let long = vec![b'a'; PATH_BYTES];
        assert_eq!(put_request(&mut b, 1, 0, 0, 3, 0, &long, b""), Some(HEAD + PATH_BYTES), "4096 bytes");
        let longer = vec![b'a'; PATH_BYTES + 1];
        assert!(put_request(&mut b, 1, 0, 0, 3, 0, &longer, b"").is_none(), "past 4096");
        assert!(put_request(&mut b[..30], 1, 0, 0, 3, 0, b"C:\\G\\xxxx", b"").is_none(), "does not fit");
    }

    #[test]
    fn patterns_match_as_windows_does() {
        assert!(matches(b"*", b"a.json") && matches(b"*.JSON", b"mod.json") && !matches(b"*.json", b"mod.jsonx"));
        assert!(
            matches(b"a?c", b"ABC") && !matches(b"a?c", b"ac") && matches(b"a*b*c", b"axxbyyc") && matches(b"x", b"X")
        );
        assert!(matches(b"**", b"") && !matches(b"", b"a") && matches(b"", b""));
    }
}
