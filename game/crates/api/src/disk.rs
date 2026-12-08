//! The files the mod API reads and writes: the mods folder, `profile.json` and its trust file, the system mods' folders,
//! the mods' stores. All of it goes through [`Disk`], so the loader and the stores are tested over [`MemDisk`] (and
//! from any thread: the stores' writer is one of its own), and the game runs over [`OsDisk`].
//!
//! A mod's own files are read only from inside its folder, never through a link at any part of the path
//! ([`Disk::read_inside`]): a mod cannot reach a file of the player's by a link it ships.

use std::collections::BTreeMap;
use std::io::Read as _;
use std::path::{Component, Path, PathBuf};
use std::sync::Mutex;

/// What a folder's entry is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EntryKind {
    /// A plain file.
    File,
    /// A folder (not a link).
    Dir,
    /// Anything else: a link, a device, a FIFO.
    Other,
}

/// One entry of a folder.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry {
    /// Its name, `None` when it is not UTF-8 (never one Longshot ships or names).
    pub name: Option<String>,
    /// What it is (a link is [`EntryKind::Other`], never followed).
    pub kind: EntryKind,
}

/// Why a file could not be read. Its code is stable.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum DiskError {
    /// There is no such file (or folder on the way).
    #[error("no such file")]
    Missing,
    /// It is larger than the reader takes.
    #[error("it is larger than the {0} bytes it may be")]
    TooLarge(usize),
    /// It is not a plain file (a folder, a device).
    #[error("not a file")]
    NotAFile,
    /// A part of its path is a link.
    #[error("a link (a mod's files are read from its own folder only)")]
    Link,
    /// A name that cannot be a mod's file.
    #[error("\"{0}\" is not a name a mod's file may have")]
    BadName(String),
    /// The system refused, for its own reason.
    #[error("{0}")]
    Io(String),
}

impl DiskError {
    /// The stable code: 1 missing, 2 too large, 3 not a file, 4 a link, 5 a bad name, 6 the system's.
    #[must_use]
    pub fn code(&self) -> u16 {
        match self {
            DiskError::Missing => 1,
            DiskError::TooLarge(_) => 2,
            DiskError::NotAFile => 3,
            DiskError::Link => 4,
            DiskError::BadName(_) => 5,
            DiskError::Io(_) => 6,
        }
    }
}

/// The file system, as the mod API uses it. Any thread.
pub trait Disk: Send + Sync {
    /// A whole file of at most `limit` bytes.
    fn read(&self, path: &Path, limit: usize) -> Result<Vec<u8>, DiskError>;
    /// The file `rel` (`/` between its parts) inside `root`, at most `limit` bytes, with no link at any part below
    /// `root`. Its name's parts are checked first ([`part_ok`]).
    fn read_inside(&self, root: &Path, rel: &str, limit: usize) -> Result<Vec<u8>, DiskError>;
    /// A folder's entries, `.` and `..` left out; `None` when it cannot be read.
    fn list(&self, dir: &Path) -> Option<Vec<Entry>>;
    /// What `path` is, a link not followed; `None` when there is nothing.
    fn kind(&self, path: &Path) -> Option<EntryKind>;
    /// A plain file's size in bytes and its last write (100 ns ticks since 1970, 0 when not known), a link not
    /// followed; `None` when it is not a plain file. The RomFS layers keep both, to see a file edited in place.
    fn meta(&self, path: &Path) -> Option<(u64, u64)> {
        let _ = path;
        None
    }
    /// The source of the mod store's pin whose folder is `path` (its record's source URL, `crate::store_disk`): `None`
    /// for anything else. The trust file binds a store mod's yes to it (`loader::trust`).
    fn pin_source(&self, path: &Path) -> Option<String> {
        let _ = path;
        None
    }
    /// The file on the disk that holds `path`'s bytes, for a reader that opens it itself (the RomFS layers): `path`,
    /// but a blob of the mod store for a pin's file (`crate::store_disk`). Never written to.
    fn host_path(&self, path: &Path) -> PathBuf {
        path.to_path_buf()
    }
    /// The file written whole and moved over the old one, so a crash never leaves half of it: `true` written.
    fn write_atomic(&self, path: &Path, data: &[u8]) -> bool;
    /// The file written in place (an existing one overwritten and cut to the new length, else made): for a file the
    /// sandbox's rule names, which a move over it would lose. `true` written whole; `false` leaves it as it was, as far
    /// as the disk lets that be put back ([`replace_in_place`]).
    fn write_in_place(&self, path: &Path, data: &[u8]) -> bool;
    /// A file moved over another: `true` moved.
    fn rename(&self, from: &Path, to: &Path) -> bool;
    /// A file removed: `true` when it is not there now.
    fn remove_file(&self, path: &Path) -> bool;
    /// An empty folder removed.
    fn remove_dir(&self, path: &Path) -> bool;
    /// The folder and every one above it made.
    fn make_dirs(&self, path: &Path) -> bool;
    /// The profile folder `profile`'s edit lock (`launcher_profile::edit_lock`, the launcher's and the builder's), held
    /// while the returned value lives: `None` when another edit held it for the whole wait, or it can't be made. A disk
    /// over another passes it on; one no other program edits (the tests') needs none ([`EditLock::none`]). No default,
    /// so no disk over the system's leaves it out unseen.
    fn edit_lock(&self, profile: &Path) -> Option<EditLock>;
    /// Whether it writes at all (`false`: a reading of the profile that never changes it, as the mod tools' `installed`
    /// is): what would only be tried and fail is not.
    fn writes(&self) -> bool {
        true
    }
}

/// A file opened to be written in place ([`replace_in_place`]): its bytes read and written from a place, cut to a
/// length, and kept on the disk.
pub trait InPlace: std::io::Read + std::io::Write + std::io::Seek {
    /// Cut (or grown) to `len` bytes.
    ///
    /// # Errors
    /// The system's, when it could not be.
    fn cut(&mut self, len: u64) -> std::io::Result<()>;
    /// On the disk.
    ///
    /// # Errors
    /// The system's, when it could not be.
    fn sync(&mut self) -> std::io::Result<()>;
}

impl InPlace for std::fs::File {
    fn cut(&mut self, len: u64) -> std::io::Result<()> {
        self.set_len(len)
    }
    fn sync(&mut self) -> std::io::Result<()> {
        self.sync_all()
    }
}

/// `f`'s bytes replaced by `data` in place: written over from its start, cut to their length, and on the disk before
/// it says so (the trust file holds the player's answers): `true` written whole. When they do not all land (a write,
/// the cut or the sync fails part way), what it held is put back, so a failure leaves the file as it was, not part of
/// each. Only that failing too leaves it otherwise; a reader of a trust file or a list then finds no list in it and takes
/// nothing from it. A file whose bytes cannot be read first is not written.
pub fn replace_in_place(f: &mut impl InPlace, data: &[u8]) -> bool {
    let mut old = Vec::new();
    if f.read_to_end(&mut old).is_err() {
        return false;
    }
    if put_in_place(f, data) {
        return true;
    }
    let _ = put_in_place(f, &old);
    false
}

/// `bytes` written over `f` from its start, it cut to their length and synced: `true` all of it.
fn put_in_place(f: &mut impl InPlace, bytes: &[u8]) -> bool {
    f.seek(std::io::SeekFrom::Start(0)).is_ok()
        && f.write_all(bytes).is_ok()
        && f.flush().is_ok()
        && f.cut(bytes.len() as u64).is_ok()
        && f.sync().is_ok()
}

/// A profile's edit lock while it lives ([`Disk::edit_lock`]).
pub struct EditLock {
    _guard: Option<launcher_profile::EditGuard>,
}

impl EditLock {
    /// None to hold: a disk no other program edits.
    #[must_use]
    pub fn none() -> EditLock {
        EditLock { _guard: None }
    }
}

/// How long the game waits for another program's edit of the profile: less than theirs, so a frame's edit gives up
/// sooner (it is kept for the run and asked again at the next start).
pub const EDIT_WAIT: std::time::Duration = std::time::Duration::from_millis(500);

/// A part of a path inside a mod: what every system can hold as a name, and nothing that leaves the folder or names a
/// device (`CON`, `NUL`, `COM1`, ..., with any extension, and with a superscript digit).
#[must_use]
pub fn part_ok(p: &str) -> bool {
    const DEVICES: [&str; 6] = ["CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"];
    if p.is_empty() || p == "." || p == ".." || p.ends_with(['.', ' ']) {
        return false;
    }
    if p.bytes().any(|c| c < 0x20 || c == 0x7f || b"<>:\"|?*\\".contains(&c)) {
        return false;
    }
    let stem = p.split('.').next().unwrap_or("");
    if DEVICES.iter().any(|d| stem.eq_ignore_ascii_case(d)) {
        return false;
    }
    let up = stem.to_ascii_uppercase();
    if up.starts_with("COM") || up.starts_with("LPT") {
        let tail = &stem[3..];
        if tail.len() == 1 && tail.as_bytes()[0].is_ascii_digit() {
            return false;
        }
        if ["\u{b9}", "\u{b2}", "\u{b3}"].contains(&tail) {
            return false;
        }
    }
    true
}

/// `rel`'s parts checked as [`part_ok`] says, and that it names a file (no trailing `/`).
pub fn rel_ok(rel: &str) -> Result<Vec<&str>, DiskError> {
    if rel.is_empty() || rel.ends_with('/') {
        return Err(DiskError::BadName(rel.to_owned()));
    }
    let parts: Vec<&str> = rel.split('/').collect();
    if parts.iter().all(|p| part_ok(p)) { Ok(parts) } else { Err(DiskError::BadName(rel.to_owned())) }
}

/// The real file system (`std::fs`, and the host's atomic write).
#[derive(Debug, Default, Clone, Copy)]
pub struct OsDisk;

fn io(e: &std::io::Error) -> DiskError {
    if e.kind() == std::io::ErrorKind::NotFound { DiskError::Missing } else { DiskError::Io(e.to_string()) }
}

fn read_limited(mut f: std::fs::File, limit: usize) -> Result<Vec<u8>, DiskError> {
    let meta = f.metadata().map_err(|e| io(&e))?;
    if !meta.is_file() {
        return Err(DiskError::NotAFile);
    }
    if meta.len() > limit as u64 {
        return Err(DiskError::TooLarge(limit));
    }
    let mut out = Vec::with_capacity(meta.len() as usize);
    // (one byte more than the limit: a file that grew since is refused, never cut short)
    std::io::Read::by_ref(&mut f).take(limit as u64 + 1).read_to_end(&mut out).map_err(|e| io(&e))?;
    if out.len() > limit {
        return Err(DiskError::TooLarge(limit));
    }
    Ok(out)
}

impl Disk for OsDisk {
    fn read(&self, path: &Path, limit: usize) -> Result<Vec<u8>, DiskError> {
        read_limited(std::fs::File::open(path).map_err(|e| io(&e))?, limit)
    }

    fn read_inside(&self, root: &Path, rel: &str, limit: usize) -> Result<Vec<u8>, DiskError> {
        let parts = rel_ok(rel)?;
        // (every folder on the way below root, then the file itself: none may be a link. Looked at before the open
        // and the open's own file checked after it)
        let mut at = root.to_path_buf();
        for (i, p) in parts.iter().enumerate() {
            at.push(p);
            let meta = std::fs::symlink_metadata(&at).map_err(|e| io(&e))?;
            if meta.file_type().is_symlink() {
                return Err(DiskError::Link);
            }
            let last = i + 1 == parts.len();
            if !last && !meta.is_dir() {
                return Err(DiskError::Missing);
            }
            if last && !meta.is_file() {
                return Err(DiskError::NotAFile);
            }
        }
        read_limited(std::fs::File::open(&at).map_err(|e| io(&e))?, limit)
    }

    fn list(&self, dir: &Path) -> Option<Vec<Entry>> {
        let rd = std::fs::read_dir(dir).ok()?;
        let mut out = Vec::new();
        for e in rd.flatten() {
            let kind = match e.file_type() {
                Ok(t) if t.is_symlink() => EntryKind::Other,
                Ok(t) if t.is_dir() => EntryKind::Dir,
                Ok(t) if t.is_file() => EntryKind::File,
                _ => EntryKind::Other,
            };
            out.push(Entry { name: e.file_name().into_string().ok(), kind });
        }
        Some(out)
    }

    fn kind(&self, path: &Path) -> Option<EntryKind> {
        let m = std::fs::symlink_metadata(path).ok()?;
        Some(if m.file_type().is_symlink() {
            EntryKind::Other
        } else if m.is_dir() {
            EntryKind::Dir
        } else if m.is_file() {
            EntryKind::File
        } else {
            EntryKind::Other
        })
    }

    fn meta(&self, path: &Path) -> Option<(u64, u64)> {
        let m = std::fs::symlink_metadata(path).ok()?;
        if !m.is_file() {
            return None;
        }
        let ticks = m
            .modified()
            .ok()
            .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
            .map_or(0, |d| u64::try_from(d.as_nanos() / 100).unwrap_or(u64::MAX));
        Some((m.len(), ticks))
    }

    fn write_atomic(&self, path: &Path, data: &[u8]) -> bool {
        host_sys::files::atomic_write(path, data)
    }

    fn write_in_place(&self, path: &Path, data: &[u8]) -> bool {
        // (the file there opened first, never asked to be made: a sandbox may let the game write a file it names and make
        // none. Made by this write only when it was not there, as the open that made it says, never a look before it,
        // which another program's file made in between would make wrong; one made in between is opened as theirs)
        let there = || std::fs::OpenOptions::new().read(true).write(true).open(path);
        let (mut f, made) = match there() {
            Ok(f) => (f, false),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                match std::fs::OpenOptions::new().read(true).write(true).create_new(true).open(path) {
                    Ok(f) => (f, true),
                    Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => match there() {
                        Ok(f) => (f, false),
                        Err(_) => return false,
                    },
                    Err(_) => return false,
                }
            }
            Err(_) => return false,
        };
        if replace_in_place(&mut f, data) {
            return true;
        }
        // (a file this write made goes again: no empty one is left where there was none)
        drop(f);
        if made {
            let _ = std::fs::remove_file(path);
        }
        false
    }

    fn edit_lock(&self, profile: &Path) -> Option<EditLock> {
        launcher_profile::EditGuard::take(profile, EDIT_WAIT).ok().map(|g| EditLock { _guard: Some(g) })
    }

    fn rename(&self, from: &Path, to: &Path) -> bool {
        std::fs::rename(from, to).is_ok()
    }

    fn remove_file(&self, path: &Path) -> bool {
        match std::fs::remove_file(path) {
            Ok(()) => true,
            Err(e) => e.kind() == std::io::ErrorKind::NotFound,
        }
    }

    fn remove_dir(&self, path: &Path) -> bool {
        std::fs::remove_dir(path).is_ok()
    }

    fn make_dirs(&self, path: &Path) -> bool {
        std::fs::create_dir_all(path).is_ok()
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
enum MemNode {
    File(Vec<u8>),
    Dir,
    Link,
}

/// A file system in memory, for tests: paths are kept as they are given (`/` between parts), folders made as files
/// are put.
#[derive(Debug, Default)]
pub struct MemDisk {
    nodes: Mutex<BTreeMap<PathBuf, MemNode>>,
}

fn clean(p: &Path) -> PathBuf {
    p.components().filter(|c| !matches!(c, Component::CurDir)).collect()
}

impl MemDisk {
    /// An empty one.
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    fn with<R>(&self, f: impl FnOnce(&mut BTreeMap<PathBuf, MemNode>) -> R) -> R {
        f(&mut self.nodes.lock().unwrap_or_else(std::sync::PoisonError::into_inner))
    }

    fn dirs_above(nodes: &mut BTreeMap<PathBuf, MemNode>, p: &Path) {
        let mut a = p.parent();
        while let Some(d) = a {
            if d.as_os_str().is_empty() {
                break;
            }
            nodes.entry(d.to_path_buf()).or_insert(MemNode::Dir);
            a = d.parent();
        }
    }

    /// A file put there, with the folders above it.
    pub fn put(&self, path: impl AsRef<Path>, data: impl Into<Vec<u8>>) {
        let p = clean(path.as_ref());
        self.with(|n| {
            Self::dirs_above(n, &p);
            n.insert(p, MemNode::File(data.into()));
        });
    }

    /// A link put there (never followed: what a mod's link would be).
    pub fn put_link(&self, path: impl AsRef<Path>) {
        let p = clean(path.as_ref());
        self.with(|n| {
            Self::dirs_above(n, &p);
            n.insert(p, MemNode::Link);
        });
    }

    /// A file's bytes now.
    #[must_use]
    pub fn get(&self, path: impl AsRef<Path>) -> Option<Vec<u8>> {
        let p = clean(path.as_ref());
        self.with(|n| match n.get(&p) {
            Some(MemNode::File(d)) => Some(d.clone()),
            _ => None,
        })
    }

    /// A file's text now.
    #[must_use]
    pub fn text(&self, path: impl AsRef<Path>) -> Option<String> {
        self.get(path).map(|b| String::from_utf8_lossy(&b).into_owned())
    }
}

impl Disk for MemDisk {
    fn read(&self, path: &Path, limit: usize) -> Result<Vec<u8>, DiskError> {
        let p = clean(path);
        self.with(|n| match n.get(&p) {
            None => Err(DiskError::Missing),
            Some(MemNode::File(d)) if d.len() > limit => Err(DiskError::TooLarge(limit)),
            Some(MemNode::File(d)) => Ok(d.clone()),
            Some(_) => Err(DiskError::NotAFile),
        })
    }

    fn read_inside(&self, root: &Path, rel: &str, limit: usize) -> Result<Vec<u8>, DiskError> {
        let parts = rel_ok(rel)?;
        let mut at = clean(root);
        self.with(|n| {
            for (i, p) in parts.iter().enumerate() {
                at.push(p);
                let last = i + 1 == parts.len();
                match n.get(&at) {
                    None => return Err(DiskError::Missing),
                    Some(MemNode::Link) => return Err(DiskError::Link),
                    Some(MemNode::Dir) if last => return Err(DiskError::NotAFile),
                    Some(MemNode::File(_)) if !last => return Err(DiskError::Missing),
                    Some(MemNode::File(d)) if d.len() > limit => return Err(DiskError::TooLarge(limit)),
                    Some(MemNode::File(d)) => return Ok(d.clone()),
                    Some(MemNode::Dir) => {}
                }
            }
            Err(DiskError::Missing)
        })
    }

    fn list(&self, dir: &Path) -> Option<Vec<Entry>> {
        let d = clean(dir);
        self.with(|n| {
            if !matches!(n.get(&d), Some(MemNode::Dir)) && !d.as_os_str().is_empty() {
                return None;
            }
            Some(
                n.iter()
                    .filter(|(p, _)| p.parent() == Some(d.as_path()))
                    .map(|(p, node)| Entry {
                        name: p.file_name().and_then(|f| f.to_str()).map(str::to_owned),
                        kind: match node {
                            MemNode::File(_) => EntryKind::File,
                            MemNode::Dir => EntryKind::Dir,
                            MemNode::Link => EntryKind::Other,
                        },
                    })
                    .collect(),
            )
        })
    }

    fn kind(&self, path: &Path) -> Option<EntryKind> {
        let p = clean(path);
        self.with(|n| {
            n.get(&p).map(|node| match node {
                MemNode::File(_) => EntryKind::File,
                MemNode::Dir => EntryKind::Dir,
                MemNode::Link => EntryKind::Other,
            })
        })
    }

    fn meta(&self, path: &Path) -> Option<(u64, u64)> {
        let p = clean(path);
        self.with(|n| match n.get(&p) {
            Some(MemNode::File(d)) => Some((d.len() as u64, 0)),
            _ => None,
        })
    }

    fn write_atomic(&self, path: &Path, data: &[u8]) -> bool {
        let p = clean(path);
        self.with(|n| {
            if !p.parent().is_none_or(|d| d.as_os_str().is_empty() || matches!(n.get(d), Some(MemNode::Dir))) {
                return false;
            }
            n.insert(p, MemNode::File(data.to_vec()));
            true
        })
    }

    fn write_in_place(&self, path: &Path, data: &[u8]) -> bool {
        self.write_atomic(path, data)
    }

    fn rename(&self, from: &Path, to: &Path) -> bool {
        let (f, t) = (clean(from), clean(to));
        self.with(|n| match n.remove(&f) {
            Some(node @ MemNode::File(_)) => {
                n.insert(t, node);
                true
            }
            Some(other) => {
                n.insert(f, other);
                false
            }
            None => false,
        })
    }

    fn remove_file(&self, path: &Path) -> bool {
        let p = clean(path);
        self.with(|n| {
            if matches!(n.get(&p), Some(MemNode::File(_))) {
                n.remove(&p);
            }
            !matches!(n.get(&p), Some(MemNode::File(_)))
        })
    }

    fn remove_dir(&self, path: &Path) -> bool {
        let p = clean(path);
        self.with(|n| {
            if n.keys().any(|k| k.parent() == Some(p.as_path())) || !matches!(n.get(&p), Some(MemNode::Dir)) {
                return false;
            }
            n.remove(&p);
            true
        })
    }

    fn make_dirs(&self, path: &Path) -> bool {
        let p = clean(path);
        self.with(|n| {
            Self::dirs_above(n, &p);
            if matches!(n.get(&p), Some(MemNode::File(_) | MemNode::Link)) {
                return false;
            }
            n.insert(p, MemNode::Dir);
            true
        })
    }

    fn edit_lock(&self, _profile: &Path) -> Option<EditLock> {
        Some(EditLock::none())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A file in memory whose writing fails once, after `fail_after` bytes of it.
    struct Failing {
        bytes: Vec<u8>,
        at: usize,
        written: usize,
        fail_after: Option<usize>,
    }

    impl Failing {
        fn new(bytes: &[u8], fail_after: Option<usize>) -> Self {
            Failing { bytes: bytes.to_vec(), at: 0, written: 0, fail_after }
        }
    }

    impl std::io::Read for Failing {
        fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
            let n = buf.len().min(self.bytes.len().saturating_sub(self.at));
            buf[..n].copy_from_slice(&self.bytes[self.at..self.at + n]);
            self.at += n;
            Ok(n)
        }
    }

    impl std::io::Write for Failing {
        fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
            if buf.is_empty() {
                return Ok(0);
            }
            if self.fail_after == Some(self.written) {
                self.fail_after = None;
                return Err(std::io::Error::other("the disk is full"));
            }
            if self.at == self.bytes.len() {
                self.bytes.push(buf[0]);
            } else {
                self.bytes[self.at] = buf[0];
            }
            self.at += 1;
            self.written += 1;
            Ok(1)
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }

    impl std::io::Seek for Failing {
        fn seek(&mut self, to: std::io::SeekFrom) -> std::io::Result<u64> {
            let std::io::SeekFrom::Start(n) = to else { return Err(std::io::Error::other("only from the start")) };
            self.at = usize::try_from(n).unwrap();
            Ok(n)
        }
    }

    impl InPlace for Failing {
        fn cut(&mut self, len: u64) -> std::io::Result<()> {
            self.bytes.resize(usize::try_from(len).unwrap(), 0);
            Ok(())
        }
        fn sync(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }

    /// A write in place that fails part way leaves the file as it was, never part old and part new; one that lands is
    /// the new bytes alone, cut to their length.
    #[test]
    fn a_write_in_place_that_fails_part_way_puts_back_what_was_there() {
        // (their first bytes differ: part of each shows however soon the write fails)
        let old = b"OLD: the file as it was, its bytes all kept";
        let new = b"new: what was asked to be written, longer than what it was";
        for after in [0, 1, 10, old.len(), new.len() - 1] {
            let mut f = Failing::new(old, Some(after));
            assert!(!replace_in_place(&mut f, new), "failed after {after} bytes");
            assert_eq!(f.bytes, old, "failed after {after} bytes: as it was");
        }
        let mut f = Failing::new(new, None);
        assert!(replace_in_place(&mut f, old));
        assert_eq!(f.bytes, old, "the new bytes alone, cut to their length");
        // (a file made for the write: empty again when it fails)
        let mut f = Failing::new(b"", Some(3));
        assert!(!replace_in_place(&mut f, new));
        assert!(f.bytes.is_empty());
    }

    /// The operating system's disk's edit lock is the profile's, the launcher's and the builder's: not taken while one
    /// of theirs holds it, and theirs waits while the game's is held.
    #[test]
    fn the_os_disks_edit_lock_is_the_launchers() {
        let dir = std::env::temp_dir().join(format!("longshot-edit-lock-{}", std::process::id()));
        let theirs = launcher_profile::edit_lock(&dir).expect("the launcher's lock");
        assert!(OsDisk.edit_lock(&dir).is_none(), "held by another program's edit: not taken");
        drop(theirs);
        let ours = OsDisk.edit_lock(&dir);
        assert!(ours.is_some(), "free: taken");
        assert!(
            launcher_profile::EditGuard::take(&dir, std::time::Duration::from_millis(50)).is_err(),
            "the launcher waits while it is held"
        );
        drop(ours);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn names_a_mod_file_may_have() {
        for ok in ["main.js", "a b", "con2.txt", "x.y.z"] {
            assert!(part_ok(ok), "{ok}");
        }
        for bad in ["", ".", "..", "a.", "a ", "a:b", "CON", "nul.txt", "COM1", "lpt9.log", "COM\u{b9}", "a\\b"] {
            assert!(!part_ok(bad), "{bad}");
        }
        assert!(rel_ok("dir/").is_err());
    }

    #[test]
    fn reads_inside_never_through_a_link() {
        let d = MemDisk::new();
        d.put("/m/a/src/main.js", "x");
        d.put_link("/m/a/lib");
        assert_eq!(d.read_inside(Path::new("/m/a"), "src/main.js", 10), Ok(b"x".to_vec()));
        assert_eq!(d.read_inside(Path::new("/m/a"), "lib/x.js", 10), Err(DiskError::Link));
        assert_eq!(d.read_inside(Path::new("/m/a"), "src", 10), Err(DiskError::NotAFile));
        assert_eq!(d.read_inside(Path::new("/m/a"), "src/main.js", 0), Err(DiskError::TooLarge(0)));
        assert_eq!(d.read_inside(Path::new("/m/a"), "../a/src/main.js", 10).unwrap_err().code(), 5);
        let names: Vec<_> = d.list(Path::new("/m/a")).unwrap().into_iter().map(|e| (e.name.unwrap(), e.kind)).collect();
        assert_eq!(names, [("lib".into(), EntryKind::Other), ("src".into(), EntryKind::Dir)]);
    }
}
