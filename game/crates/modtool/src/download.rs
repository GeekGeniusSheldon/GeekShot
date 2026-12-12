//! A mod's download written to the disk as it arrives, never held in memory: a release's file, an `.lsmod` source,
//! a git host's archive of a commit. At most [`DOWNLOAD_MAX`] bytes: a server that says more (its `Content-Length`)
//! is refused before anything is written, and a body that runs past it is cut there. The disk the download goes to
//! is asked first for room (`game_files::disk::free_bytes`, as `mod import` asks): a download it has no room for is
//! refused before it starts when its size is said, and stopped where it would fill the disk when it is not.
//!
//! The file is written into a scratch folder of the builder's cache (`<cache>/mods/tmp/...`, never the system's temp
//! folder), under a name of its own, its SHA-256 computed as it is written. Whatever fails, the file goes: a
//! [`Downloaded`] is removed when dropped, and a download that fails removes what it wrote before it returns.

use std::io::{Read, Write};
use std::path::{Path, PathBuf};

use content::archive::Digest as _;

use crate::net::{NetError, Watch};
use crate::ops::OpError;

/// The most bytes one download of a mod may have (8 GiB): a release's file, an `.lsmod` source, a git host's
/// archive of a commit. A fetched mod's files together are held to it too (a package unpacked, a git checkout). A mod
/// from the player's own disk (`mod add`, `mod import`) has no such limit: only its disk's room and each file's
/// (`mod_store::FILE_MAX`).
pub const DOWNLOAD_MAX: u64 = 8 << 30;

/// Bytes read and written at a time.
const CHUNK: usize = 1 << 16;

/// A folder of the cache for one fetch or install, removed whole when dropped (its downloads, unpacked packages and
/// git checkouts with it).
#[derive(Debug)]
pub struct ScratchDir(PathBuf);

impl ScratchDir {
    /// The folder `path`, made (emptied first when something was left there).
    pub fn new(path: PathBuf) -> Result<Self, OpError> {
        let _ = build_core::fsx::remove_tree(&path);
        std::fs::create_dir_all(&path).map_err(|e| OpError::new("failed", format!("{}: {e}", path.display())))?;
        Ok(Self(path))
    }

    /// Its path.
    #[must_use]
    pub fn path(&self) -> &Path {
        &self.0
    }
}

impl Drop for ScratchDir {
    fn drop(&mut self) {
        // (a git checkout's read-only files, on Windows, would refuse the removal)
        crate::service::writable(&self.0);
        let _ = build_core::fsx::remove_tree(&self.0);
    }
}

/// A download on the disk: its file (removed when this is dropped), its bytes and their SHA-256.
#[derive(Debug)]
pub struct Downloaded {
    /// The file.
    pub path: PathBuf,
    /// Its bytes.
    pub size: u64,
    /// Their SHA-256 (lower-case hex).
    pub sha256: String,
}

impl Drop for Downloaded {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.path);
    }
}

/// The body `body` written to a new file in `dir` (made if missing): at most `cap` bytes, `declared` the size the
/// server said (`None`: not said), refused before anything is written when that is more than `cap` or than the disk's
/// room, and stopped when the body runs past either. On any error the file is gone.
pub fn to_file(
    body: &mut dyn Read,
    declared: Option<u64>,
    cap: u64,
    dir: &Path,
    url: &str,
    watch: &Watch<'_>,
) -> Result<Downloaded, NetError> {
    std::fs::create_dir_all(dir).map_err(|e| NetError::Failed(format!("{}: {e}", dir.display())))?;
    to_file_with(body, declared, cap, game_files::disk::free_bytes(dir), dir, url, watch)
}

/// [`to_file`] with the disk's room given (`None`: not known).
pub(crate) fn to_file_with(
    body: &mut dyn Read,
    declared: Option<u64>,
    cap: u64,
    free: Option<u64>,
    dir: &Path,
    url: &str,
    watch: &Watch<'_>,
) -> Result<Downloaded, NetError> {
    if declared.is_some_and(|d| d > cap) {
        return Err(NetError::TooBig(url.into(), cap));
    }
    if let (Some(d), Some(f)) = (declared, free)
        && d > f
    {
        return Err(NetError::NoSpace(url.into(), d, f));
    }
    let path = build_core::fsx::temporary(&dir.join("download"));
    let mut file =
        std::fs::File::create_new(&path).map_err(|e| NetError::Failed(format!("{}: {e}", path.display())))?;
    let copied = copy(body, &mut file, declared, cap, free, url, watch).and_then(|got| {
        file.flush().map_err(|e| NetError::Failed(format!("{}: {e}", path.display())))?;
        Ok(got)
    });
    // (closed before it is removed or used: Windows removes no open file)
    drop(file);
    match copied {
        Ok((size, sha256)) => Ok(Downloaded { path, size, sha256 }),
        Err(e) => {
            let _ = std::fs::remove_file(&path);
            Err(e)
        }
    }
}

/// `body` copied into `out` a chunk at a time and hashed: its bytes and SHA-256.
fn copy(
    body: &mut dyn Read,
    out: &mut dyn Write,
    declared: Option<u64>,
    cap: u64,
    free: Option<u64>,
    url: &str,
    watch: &Watch<'_>,
) -> Result<(u64, String), NetError> {
    let mut buf = vec![0u8; CHUNK];
    let mut hash = content::archive::Sha256::new();
    let mut total = 0u64;
    loop {
        if (watch.cancelled)() {
            return Err(NetError::Cancelled);
        }
        let n = match body.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => n,
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(_) if (watch.cancelled)() => return Err(NetError::Cancelled),
            Err(e) => return Err(NetError::Failed(format!("{url}: {e}"))),
        };
        total += n as u64;
        if total > cap {
            return Err(NetError::TooBig(url.into(), cap));
        }
        if let Some(f) = free.filter(|&f| total > f) {
            return Err(NetError::NoSpace(url.into(), total, f));
        }
        hash.update(&buf[..n]);
        out.write_all(&buf[..n]).map_err(|e| {
            if e.kind() == std::io::ErrorKind::StorageFull {
                NetError::NoSpace(url.into(), total, free.unwrap_or(0))
            } else {
                NetError::Failed(format!("{url}: {e}"))
            }
        })?;
        (watch.progress)(total, declared.unwrap_or(0));
    }
    Ok((total, format!("{:x}", hash.finalize())))
}

/// The size the last response of `headers` (curl's `-D`: each response's status line and headers, redirects first)
/// says its body has: its `Content-Length`, `None` when it says none.
#[must_use]
pub fn declared_length(headers: &str) -> Option<u64> {
    let last = headers.rsplit_once("\nHTTP/").map_or(headers, |(_, l)| l);
    last.lines().find_map(|l| {
        let (k, v) = l.split_once(':')?;
        k.trim().eq_ignore_ascii_case("content-length").then(|| v.trim().parse().ok()).flatten()
    })
}

/// The status of the last response in `headers` (curl's `-D`, redirects first): `None` when there is none.
#[must_use]
pub fn final_status(headers: &str) -> Option<u16> {
    let last = headers.rsplit_once("\nHTTP/").map_or(headers.strip_prefix("HTTP/")?, |(_, l)| l);
    last.split_whitespace().nth(1)?.parse().ok()
}

/// The last response's `Retry-After` in seconds (an HTTP date is not read: `None`).
#[must_use]
pub fn retry_after(headers: &str) -> Option<std::time::Duration> {
    let last = headers.rsplit_once("\nHTTP/").map_or(headers, |(_, l)| l);
    last.lines().find_map(|l| {
        let (k, v) = l.split_once(':')?;
        k.trim()
            .eq_ignore_ascii_case("retry-after")
            .then(|| v.trim().parse().ok().map(std::time::Duration::from_secs))?
    })
}

/// [`declared_length`] of curl's headers file at `path`, read as bytes: a header of other bytes than UTF-8 (a file's
/// name in `Content-Disposition`) leaves the others readable. `None` when the file can't be read.
#[must_use]
pub fn declared_length_in(path: &Path) -> Option<u64> {
    std::fs::read(path).ok().and_then(|h| declared_length(&String::from_utf8_lossy(&h)))
}

#[cfg(test)]
mod tests {

    /// A header of other bytes than UTF-8 (a file's name in `Content-Disposition`) leaves the size readable: the disk's
    /// room is checked before the first byte.
    #[test]
    fn a_header_not_in_utf_8_leaves_the_length_readable() {
        let tmp = crate::testing::Scratch::new("download-headers");
        let heads = tmp.path().join("headers");
        let mut h = b"HTTP/1.1 200 OK\r\nContent-Disposition: attachment; filename=\"caf\xe9.lsmod\"\r\n".to_vec();
        h.extend_from_slice(b"Content-Length: 1234\r\n\r\n");
        std::fs::write(&heads, h).unwrap();
        assert_eq!(declared_length_in(&heads), Some(1234));
        assert_eq!(declared_length_in(&tmp.path().join("none")), None);
    }

    use super::*;

    fn files_in(dir: &Path) -> Vec<String> {
        std::fs::read_dir(dir).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect()
    }

    /// A reader of `len` bytes made as they are read: no body of that size is ever in memory.
    fn body(len: u64) -> impl Read {
        std::io::repeat(b'm').take(len)
    }

    /// A download past the 512 MiB packages were held to is written to the disk as it comes, whole, with its hash:
    /// before, every download was read into memory and refused past 512 MiB.
    #[test]
    fn a_download_past_512_mib_is_streamed_to_the_disk() {
        let tmp = crate::testing::Scratch::new("download-large");
        let len = (512 << 20) + 4097;
        let d =
            to_file(&mut body(len), Some(len), DOWNLOAD_MAX, tmp.path(), "https://h/x.lsmod", &Watch::none()).unwrap();
        assert_eq!(d.size, len);
        assert_eq!(std::fs::metadata(&d.path).unwrap().len(), len);
        assert!(d.path.starts_with(tmp.path()), "written in the folder given");
        // (the hash of the bytes, computed as they went by)
        let mut h = content::archive::Sha256::new();
        let mut b = body(len);
        let mut buf = vec![0u8; CHUNK];
        loop {
            let n = b.read(&mut buf).unwrap();
            if n == 0 {
                break;
            }
            h.update(&buf[..n]);
        }
        assert_eq!(d.sha256, format!("{:x}", h.finalize()));
        let path = d.path.clone();
        drop(d);
        assert!(!path.exists(), "removed when dropped");
    }

    #[test]
    fn past_8_gib_is_refused_by_its_header_before_anything_is_read_or_written() {
        let tmp = crate::testing::Scratch::new("download-header");
        assert_eq!(DOWNLOAD_MAX, 8 * 1024 * 1024 * 1024);
        // (a body that would take minutes to read: the refusal comes first)
        let e = to_file(&mut body(u64::MAX), Some(DOWNLOAD_MAX + 1), DOWNLOAD_MAX, tmp.path(), "u", &Watch::none())
            .unwrap_err();
        assert_eq!(e, NetError::TooBig("u".into(), DOWNLOAD_MAX));
        assert!(files_in(tmp.path()).is_empty());
    }

    #[test]
    fn a_body_past_the_cap_is_cut_there_and_its_file_removed() {
        let tmp = crate::testing::Scratch::new("download-body");
        // (a server that says nothing, or less than it sends; the cap smaller than 8 GiB so the test reads little)
        for declared in [None, Some(10)] {
            let read = std::cell::Cell::new(0u64);
            let progress = |done, _| read.set(done);
            let watch = Watch { cancelled: &|| false, progress: &progress };
            let e = to_file(&mut body(u64::MAX), declared, 1 << 20, tmp.path(), "u", &watch).unwrap_err();
            assert_eq!(e, NetError::TooBig("u".into(), 1 << 20));
            assert!(read.get() <= 1 << 20, "stopped at the cap");
            assert!(files_in(tmp.path()).is_empty(), "its file removed");
        }
    }

    #[test]
    fn no_room_is_refused_before_writing_and_a_body_that_fills_the_disk_is_stopped() {
        let tmp = crate::testing::Scratch::new("download-space");
        let w = Watch::none();
        let e = to_file_with(&mut body(1000), Some(1000), DOWNLOAD_MAX, Some(999), tmp.path(), "u", &w).unwrap_err();
        assert_eq!(e, NetError::NoSpace("u".into(), 1000, 999));
        assert!(files_in(tmp.path()).is_empty(), "nothing written");
        let e = to_file_with(&mut body(200_000), None, DOWNLOAD_MAX, Some(100_000), tmp.path(), "u", &w).unwrap_err();
        assert!(matches!(e, NetError::NoSpace(..)), "{e:?}");
        assert!(files_in(tmp.path()).is_empty(), "what it wrote removed");
        assert_eq!(crate::sources::net_error(e).code, "no_space");
    }

    #[test]
    fn a_failed_or_cancelled_body_leaves_no_file() {
        struct Broken(u32);
        impl Read for Broken {
            fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
                self.0 += 1;
                if self.0 > 3 { Err(std::io::Error::other("connection reset")) } else { Ok(buf.len()) }
            }
        }
        let tmp = crate::testing::Scratch::new("download-fail");
        let e = to_file(&mut Broken(0), None, DOWNLOAD_MAX, tmp.path(), "u", &Watch::none()).unwrap_err();
        assert!(matches!(e, NetError::Failed(_)), "{e:?}");
        assert!(files_in(tmp.path()).is_empty());
        let n = std::cell::Cell::new(0);
        let cancelled = || {
            n.set(n.get() + 1);
            n.get() > 2
        };
        let watch = Watch { cancelled: &cancelled, progress: &|_, _| {} };
        let e = to_file(&mut body(1 << 30), None, DOWNLOAD_MAX, tmp.path(), "u", &watch).unwrap_err();
        assert_eq!(e, NetError::Cancelled);
        assert!(files_in(tmp.path()).is_empty());
    }

    #[test]
    fn the_last_responses_length_is_read_from_curls_headers() {
        let h = "HTTP/1.1 302 Found\r\nLocation: https://x\r\nContent-Length: 5\r\n\r\n\
                 HTTP/2 200\r\ncontent-length: 9000000000\r\n\r\n";
        assert_eq!(declared_length(h), Some(9_000_000_000));
        assert_eq!(declared_length("HTTP/1.1 302 Found\r\nContent-Length: 5\r\n\r\nHTTP/2 200\r\n\r\n"), None);
        assert_eq!(declared_length(""), None);
    }
}
