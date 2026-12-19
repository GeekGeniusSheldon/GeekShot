//! An archive of mods unpacked into a folder of the cache: a `.zip`, a RAR or a 7z, the formats mods are shared in
//! (GameBanana's files, a player's download given to `mod add` or `mod import`). Which one it is is read from its first
//! bytes, never from its name.
//!
//! Nothing in it is trusted. A ZIP is the game's own archive reader's (`content::archive`: each entry's compression
//! ratio and declared size, its name). A RAR (`rar-reader`) and a 7z (`sevenz-rust2`) are held to the same rules here:
//!
//! - a `\` in a name is a separator, as `/` is, in every format (a Windows tool's: Windows PowerShell 5.1's
//!   Compress-Archive, older zippers), and the name is checked as it reads with `/` (a RAR's or a 7z's empty and `.`
//!   parts are dropped, as `rar_reader::sanitize_path` does; a ZIP's are refused), but for a ZIP named as a mod's
//!   package (`.lsmod`), whose `\` is refused as everywhere a package is read;
//! - every name is checked before anything is made of it, by the rules a ZIP's names keep (`content::archive`'s: no
//!   absolute path, no drive, no `..`, no name Windows refuses, no combining mark or invisible character, so that no
//!   two names are one in another normal form, no archive in it but a mod's package, a `.lsmod`), and two names that
//!   are one on a disk that ignores case are refused;
//! - no link, device or other special entry (the Unix mode and the Windows reparse point the archive records), no
//!   password, no RAR in volumes or self-extracting;
//! - at most [`ENTRIES`] entries ([`crate::files::FILES_MAX`], what a mod may have; a 7z's counted before its reader
//!   makes room for them), the sizes they declare refused
//!   together first when the cache's disk has no room for them (`no_space`), and each entry written to exactly its
//!   declared size: a bomb is refused. No byte limit of its own past the disk's room: a download is already held to
//!   [`crate::download::DOWNLOAD_MAX`], and a player's own file to their disk;
//! - files that file managers add (`__MACOSX/`, `.DS_Store`, `Thumbs.db`, `desktop.ini`) are left out;
//! - the caller's cancel flag is looked at between entries.
//!
//! A failure removes what was unpacked.

use std::collections::BTreeMap;
use std::fs::{self, File};
use std::io::{self, BufReader, Read, Seek, Write};
use std::path::{Path, PathBuf};

use crate::gamebanana::shown;
use crate::ops::OpError;

/// The most entries an archive of mods may hold: as many as a mod's files.
pub const ENTRIES: usize = if cfg!(test) { 300 } else { crate::files::FILES_MAX };

/// The most memory a 7z's reader may use for one coder's dictionary, and the most its header may unpack to: twice
/// 7-Zip's Ultra preset's dictionary (64 MiB). (In KiB, as the reader counts it.)
const SEVENZ_MEMORY_KB: usize = 128 << 10;

/// The most bytes one file of an archive may unpack to: a mod's file's (`mod_store::FILE_MAX`), checked by what the
/// archive declares before anything is written.
pub const FILE_LIMIT: u64 = if cfg!(test) { 1 << 20 } else { mod_store::FILE_MAX };

/// What an archive is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Format {
    /// A ZIP (a `.zip`, an `.lsmod`).
    Zip,
    /// A RAR (4 or 5).
    Rar,
    /// A 7z.
    SevenZ,
}

impl Format {
    /// The format of the archive at `path`, from its first bytes; `None` when it is none of them (or unreadable).
    #[must_use]
    pub fn of(path: &Path) -> Option<Self> {
        let mut head = [0u8; 8];
        let n = File::open(path).and_then(|mut f| read_up_to(&mut f, &mut head)).ok()?;
        Self::of_bytes(&head[..n])
    }

    /// The format of an archive that starts with `head`.
    #[must_use]
    pub fn of_bytes(head: &[u8]) -> Option<Self> {
        if head.starts_with(b"PK\x03\x04") || head.starts_with(b"PK\x05\x06") {
            Some(Self::Zip)
        } else if head.starts_with(b"Rar!\x1a\x07") {
            Some(Self::Rar)
        } else if head.starts_with(b"7z\xbc\xaf\x27\x1c") {
            Some(Self::SevenZ)
        } else {
            None
        }
    }
}

fn read_up_to(f: &mut File, buf: &mut [u8]) -> io::Result<usize> {
    let mut n = 0;
    while n < buf.len() {
        match f.read(&mut buf[n..])? {
            0 => break,
            k => n += k,
        }
    }
    Ok(n)
}

/// What a ZIP given or downloaded may hold: as many entries as a mod's files, each at most `mod_store::FILE_MAX`, any
/// number of bytes the disk has room for, a mod's package (`.lsmod`) as a RAR or a 7z may, names with '\' between
/// their parts as a RAR's and a 7z's are read (a Windows tool's: Windows PowerShell 5.1's Compress-Archive); the
/// ratio, the other rules for names and the rest the archive reader's defaults.
#[must_use]
pub fn zip_limits() -> content::archive::Limits {
    content::archive::Limits {
        max_entries: u32::try_from(crate::files::FILES_MAX).unwrap_or(u32::MAX),
        max_total: u64::MAX,
        max_entry: mod_store::FILE_MAX,
        packages: true,
        backslashes: true,
        ..content::archive::Limits::default()
    }
}

/// The archive at `path` unpacked into a new folder in `scratch` (made when it is not there): that folder. Refused
/// (`failed`) when it is no ZIP, RAR or 7z, or breaks a rule above; `no_space` when the cache's disk has no room for
/// it; `cancelled` when `cancelled` says so.
pub fn unpack(path: &Path, scratch: &Path, cancelled: &dyn Fn() -> bool) -> Result<PathBuf, OpError> {
    let format = Format::of(path).ok_or_else(|| bad(path, "not a ZIP, RAR or 7z archive"))?;
    fs::create_dir_all(scratch).map_err(|e| bad(path, e))?;
    let into = build_base::fsx::temporary(&scratch.join("unpacked"));
    fs::create_dir(&into).map_err(|e| bad(path, e))?;
    let mut out = Output { source: path, into: into.clone(), spelled: BTreeMap::new(), cancelled };
    let done = match format {
        Format::Zip => unpack_zip(&mut out),
        Format::Rar => File::open(path).map_err(|e| bad(path, e)).and_then(|input| unpack_rar(input, &mut out)),
        Format::SevenZ => File::open(path).map_err(|e| bad(path, e)).and_then(|input| unpack_7z(input, &mut out)),
    };
    match done {
        Ok(()) => Ok(into),
        Err(e) => {
            let _ = build_base::fsx::remove_tree(&into);
            Err(e)
        }
    }
}

fn bad(path: &Path, why: impl std::fmt::Display) -> OpError {
    OpError::new("failed", format!("{}: {why}", path.display()))
}

/// Refused (`no_space`) when the disk holding `into` has not `bytes` free.
fn room(path: &Path, into: &Path, bytes: u64) -> Result<(), OpError> {
    match free_bytes(into) {
        Some(free) if free < bytes => Err(OpError::new(
            "no_space",
            format!("{}: unpacks to {bytes} bytes, {free} free on the cache's disk", path.display()),
        )),
        _ => Ok(()),
    }
}

#[cfg(not(test))]
fn free_bytes(into: &Path) -> Option<u64> {
    game_files::disk::free_bytes(into)
}

#[cfg(test)]
thread_local! {
    /// The free bytes [`room`] sees on this test's thread, when set.
    pub(crate) static FREE: std::cell::Cell<Option<u64>> = const { std::cell::Cell::new(None) };
}

#[cfg(test)]
fn free_bytes(into: &Path) -> Option<u64> {
    FREE.with(std::cell::Cell::get).or_else(|| game_files::disk::free_bytes(into))
}

/// The error of a read or a write that stopped: `cancelled` when the caller cancelled, else the archive's `failed`.
fn stopped(out: &Output<'_>, why: impl std::fmt::Display) -> OpError {
    if (out.cancelled)() { cancelled() } else { bad(out.source, why) }
}

fn cancelled() -> OpError {
    OpError::new("cancelled", "cancelled")
}

/// A ZIP read whole and checked by the game's archive reader ([`zip_limits`]: its names, sizes and ratio), then each
/// entry written as a RAR's or a 7z's is.
fn unpack_zip(out: &mut Output<'_>) -> Result<(), OpError> {
    let path = out.source;
    // (a file named as a mod's package (.lsmod) keeps a package's rule for '\' when it is read as a ZIP: `mod import`
    // too)
    let package = path.extension().is_some_and(|e| e.eq_ignore_ascii_case("lsmod"));
    let limits = content::archive::Limits { backslashes: !package, ..zip_limits() };
    let archive = content::archive::Archive::open(path, Some(&limits)).map_err(|e| bad(path, shown(&e.to_string())))?;
    let size = (0..archive.count()).fold(0u64, |sum, i| sum.saturating_add(archive.size(i)));
    room(path, &out.into, size)?;
    for i in 0..archive.count() {
        let name = archive.name(i).ok_or_else(|| bad(path, "an entry without a name"))?.to_owned();
        if let Some(mut file) = out.entry(&name, archive.is_folder(i))? {
            archive
                .extract(i, &mut |chunk| file.write_all(chunk))
                .map_err(|e| stopped(out, format!("{}: {e}", shown(&name))))?;
        }
    }
    Ok(())
}

/// Files that file managers and archivers add, which are no mod's.
fn junk(rel: &str) -> bool {
    rel.split('/').any(|p| matches!(p, "__MACOSX" | ".DS_Store" | "Thumbs.db" | "desktop.ini"))
}

/// Whether `rel` is a mod's package: a `.lsmod`.
fn package(rel: &str) -> bool {
    rel.rsplit_once('.').is_some_and(|(stem, ext)| !stem.is_empty() && ext.eq_ignore_ascii_case("lsmod"))
}

/// Whether a Unix mode is a plain file's, a folder's, or none said.
fn plain_mode(mode: u32) -> bool {
    matches!(mode & 0o170000, 0 | 0o100000 | 0o040000)
}

/// Where an archive's entries are written: only checked names, each once, in the folder `into`.
struct Output<'a> {
    source: &'a Path,
    into: PathBuf,
    /// Each path written or on the way to one (its folders), in lower case, and how it was spelled.
    spelled: BTreeMap<String, String>,
    cancelled: &'a dyn Fn() -> bool,
}

/// An entry's file, its writes given up when the caller cancels: a large entry stops part way.
struct Watched<'a> {
    file: File,
    cancelled: &'a dyn Fn() -> bool,
}

impl Write for Watched<'_> {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        if (self.cancelled)() {
            return Err(io::Error::other("cancelled"));
        }
        // (at most 64 KiB a write: an entry handed over whole is still looked at part way)
        self.file.write(&buf[..buf.len().min(1 << 16)])
    }

    fn flush(&mut self) -> io::Result<()> {
        self.file.flush()
    }
}

impl<'a> Output<'a> {
    /// The file to write the entry `name` to (`None`: a folder, made, or a file left out).
    fn entry(&mut self, name: &str, folder: bool) -> Result<Option<Watched<'a>>, OpError> {
        if (self.cancelled)() {
            return Err(cancelled());
        }
        let rel = rar_reader::sanitize_path(name)
            .map_err(|_| bad(self.source, format!("{}: a name that leads out of its folder", shown(name))))?;
        if rel.is_empty() || junk(&rel) {
            return Ok(None);
        }
        // (a ZIP's rules for its names, the same for a RAR's and a 7z's: a name another archive's reader would refuse
        // is refused whatever archive holds it; a mod's package, a `.lsmod`, is taken as a file, and a folder's name
        // is no archive's)
        match content::archive::check_file_name(&rel) {
            Ok(_) => {}
            Err(content::archive::ArchiveError::Nested { .. }) if folder || package(&rel) => {}
            Err(e) => return Err(bad(self.source, shown(&e.to_string()))),
        }
        // (one spelling for each folder and file in any case: `HUD/mod.toml` and `hud/a.png` are one folder on Windows
        // and two on Linux)
        let mut at = 0;
        while at < rel.len() {
            let end = rel[at..].find('/').map_or(rel.len(), |k| at + k);
            let path = &rel[..end];
            let had = self.spelled.entry(path.to_lowercase()).or_insert_with(|| path.to_owned());
            if had != path {
                return Err(bad(self.source, format!("{} and {}: one name spelled two ways", shown(path), shown(had))));
            }
            at = end + 1;
        }
        // (a name twice is refused by the second file's exclusive creation)
        let target = self.into.join(&rel);
        if folder {
            fs::create_dir_all(&target).map_err(|e| bad(self.source, e))?;
            return Ok(None);
        }
        if let Some(parent) = target.parent() {
            fs::create_dir_all(parent).map_err(|e| bad(self.source, e))?;
        }
        let file = File::create_new(&target).map_err(|e| bad(self.source, format!("{}: {e}", shown(&rel))))?;
        Ok(Some(Watched { file, cancelled: self.cancelled }))
    }
}

fn unpack_rar(input: File, out: &mut Output<'_>) -> Result<(), OpError> {
    use rar_reader::{Archive, Error, HostOs, Limits, Unsupported};
    let path = out.source;
    let mut limits = Limits::default();
    // (no byte or ratio limit of its own: solid archives pack to little; the total is held to the disk's room and each
    // entry to its declared size, which is what bounds a bomb)
    limits.max_entry_size = u64::MAX;
    limits.max_total_size = u64::MAX;
    limits.max_entries = u32::try_from(ENTRIES).unwrap_or(u32::MAX);
    limits.max_ratio = u64::MAX;
    limits.max_volumes = 1;
    limits.sfx_search = 0;
    let failure = |e: Error| match e {
        Error::Unsupported(Unsupported::EncryptedData | Unsupported::EncryptedHeaders) => {
            bad(path, "it has a password")
        }
        Error::Limit(_) => bad(path, format!("more than {ENTRIES} entries")),
        other => bad(path, format!("not a readable RAR: {other}")),
    };
    let mut archive = Archive::with_limits(BufReader::new(input), limits).map_err(failure)?;
    room(path, &out.into, archive.entries().iter().fold(0u64, |sum, e| sum.saturating_add(e.size)))?;
    if let Some(e) = archive.entries().iter().find(|e| e.size > FILE_LIMIT) {
        return Err(bad(path, format!("{}: larger than a mod's file may be ({FILE_LIMIT} bytes)", shown(&e.name))));
    }
    for i in 0..archive.entries().len() {
        let e = &archive.entries()[i];
        if e.encrypted {
            return Err(bad(path, "it has a password"));
        }
        if e.is_link() || (e.host_os == HostOs::Unix && !plain_mode(e.attributes)) {
            return Err(bad(path, format!("{}: a link or a special file", shown(&e.name))));
        }
        let (name, size, folder) = (e.name.clone(), e.size, e.is_dir());
        if let Some(mut file) = out.entry(&name, folder)?
            && archive.extract(i, &mut file).map_err(|e| if (out.cancelled)() { cancelled() } else { failure(e) })?
                != size
        {
            return Err(bad(path, format!("{}: not the size it declares", shown(&name))));
        }
    }
    Ok(())
}

fn unpack_7z(input: File, out: &mut Output<'_>) -> Result<(), OpError> {
    use sevenz_rust2::{ArchiveReader, Error, Password};
    let path = out.source;
    // (an error of ours, carried through the reader's callback)
    let ours = std::cell::RefCell::new(None::<OpError>);
    let stop = out.cancelled;
    let failure = |e: Error| -> OpError {
        if let Some(mine) = ours.borrow_mut().take() {
            return mine;
        }
        if stop() {
            return cancelled();
        }
        match e {
            Error::PasswordRequired | Error::MaybeBadPassword(_) => bad(path, "it has a password"),
            Error::UnsupportedCompressionMethod(m) if m == "AES256_SHA256" => bad(path, "it has a password"),
            other => bad(path, format!("not a readable 7z: {other}")),
        }
    };
    let mut input = BufReader::new(input);
    // (the counts first: the reader makes room for as many entries as the header says before anything is checked)
    sevenz_counts::check(&mut input, u64::try_from(ENTRIES).unwrap_or(u64::MAX), SEVENZ_MEMORY_KB).map_err(
        |e| match e {
            sevenz_counts::Refused::TooMany => bad(path, format!("more than {ENTRIES} entries")),
            sevenz_counts::Refused::Broken(why) => bad(path, format!("not a readable 7z: {why}")),
            sevenz_counts::Refused::Reader(e) => failure(e),
        },
    )?;
    input.seek(io::SeekFrom::Start(0)).map_err(|e| bad(path, e))?;
    let mut archive =
        ArchiveReader::new_with_memory_limit(input, Password::empty(), SEVENZ_MEMORY_KB).map_err(failure)?;
    archive.set_thread_count(1);
    let files = &archive.archive().files;
    if files.len() > ENTRIES {
        return Err(bad(path, format!("more than {ENTRIES} entries")));
    }
    room(path, &out.into, files.iter().fold(0u64, |sum, e| sum.saturating_add(e.size)))?;
    if let Some(e) = files.iter().find(|e| e.size > FILE_LIMIT) {
        return Err(bad(path, format!("{}: larger than a mod's file may be ({FILE_LIMIT} bytes)", shown(&e.name))));
    }
    // (7z keeps Windows' attributes in the low bits, a reparse point among them, and the Unix mode in the high ones)
    for e in files {
        let a = e.windows_attributes;
        if e.is_anti_item || (e.has_windows_attributes && (a & 0x400 != 0 || (a & 0x8000 != 0 && !plain_mode(a >> 16))))
        {
            return Err(bad(path, format!("{}: a link or a special file", shown(&e.name))));
        }
    }
    archive
        .for_each_entries(|e, input| {
            let file = match out.entry(&e.name, e.is_directory) {
                Ok(f) => f,
                Err(mine) => {
                    *ours.borrow_mut() = Some(mine);
                    return Err(io::Error::other("refused").into());
                }
            };
            if let Some(mut file) = file
                && io::copy(&mut input.take(e.size + 1), &mut file)? != e.size
            {
                *ours.borrow_mut() = Some(bad(path, format!("{}: not the size it declares", shown(&e.name))));
                return Err(io::Error::other("refused").into());
            }
            Ok(true)
        })
        .map_err(failure)
}

#[path = "unpack/sevenz_counts.rs"]
mod sevenz_counts;

#[cfg(test)]
#[path = "unpack/tests.rs"]
pub(crate) mod tests;
