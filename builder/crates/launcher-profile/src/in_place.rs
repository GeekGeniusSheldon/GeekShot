//! A file written in place, never a new one moved over it: a confined game's sandbox grants the files it was given
//! (Landlock and the Windows grant bind the file itself), and one moved over it would be refused to the game for the
//! rest of its run. What it held is read first and put back when the new bytes do not all land, so a write that fails
//! part way leaves the file as it was, never part of each: a reader of `profile.json`, `trust.json` or `settings.toml`
//! would take nothing from a mix. The game's (`api::disk::OsDisk`), the mod tools' and the builder's writes of a
//! profile's files are these.

use std::io::Read as _;
use std::path::Path;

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

/// The most a file written in place may hold before it is written: [`replace_in_place`] keeps a copy of what it held to
/// put back. A profile's files are far smaller, and their readers refuse much less (`trust.json` and `profile.json` at
/// 1 MiB: `api::loader::list::LIST_MAX`, [`crate::FILE_MAX`]); `settings.toml`, which its reader takes whole, is a few KB.
pub const KEPT_MAX: u64 = 16 << 20;

/// Links followed to the file a write makes, at most ([`write_file_in_place`]).
const LINK_HOPS: u32 = 8;

/// `f`'s bytes replaced by `data` in place: written over from its start, cut to their length, and on the disk before
/// it says so (the trust file holds the player's answers). When they do not all land (a write, the cut or the sync
/// fails part way), what it held is put back, so a failure leaves the file as it was, not part of each. Only that
/// failing too leaves it otherwise; a reader of a trust file or a list then finds no list in it and takes nothing from
/// it. A file whose bytes cannot be read first, or that holds more than [`KEPT_MAX`] of them, is not written.
///
/// # Errors
/// The first failure: the old bytes' read (or more of them than [`KEPT_MAX`], `InvalidData`: nothing written), or the new
/// bytes' write, cut or sync (what it held then put back). When putting it back fails too, the error says so, with that
/// failure beside the first: the file may then be neither.
pub fn replace_in_place(f: &mut impl InPlace, data: &[u8]) -> std::io::Result<()> {
    let mut old = Vec::new();
    std::io::Read::by_ref(f).take(KEPT_MAX + 1).read_to_end(&mut old)?;
    if old.len() as u64 > KEPT_MAX {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            format!("it holds more than {KEPT_MAX} bytes, too many to keep a copy of while it is written: not written"),
        ));
    }
    let Err(e) = put_in_place(f, data) else { return Ok(()) };
    match put_in_place(f, &old) {
        Ok(()) => Err(e),
        Err(back) => Err(std::io::Error::new(
            e.kind(),
            format!("{e}; what the file held could not be put back ({back}): it may be part old, part new"),
        )),
    }
}

/// `bytes` written over `f` from its start, it cut to their length and synced.
fn put_in_place(f: &mut impl InPlace, bytes: &[u8]) -> std::io::Result<()> {
    f.seek(std::io::SeekFrom::Start(0))?;
    f.write_all(bytes)?;
    f.flush()?;
    f.cut(bytes.len() as u64)?;
    f.sync()
}

/// The file at `path` opened to be read and written: `make` false, one there only, never made (a sandbox may let a
/// program write a file it names and make none); `make` true, a new one only (`create_new`) ([`write_file_in_place`]).
///
/// # Errors
/// The system's: not there (`make` false), already there (`make` true), or it could not be opened.
pub fn open_in_place(path: &Path, make: bool) -> std::io::Result<std::fs::File> {
    std::fs::OpenOptions::new().read(true).write(true).create_new(make).open(path)
}

/// `path` written in place with `data` ([`replace_in_place`]): the file there opened, or made when there is none (where
/// a link at `path` points, when its target is not there, as a write that follows links makes it), and a file this
/// write made taken away again when it fails, so a failure leaves no file where there was none.
///
/// One writer at a time: the caller holds the lock of what it writes (a profile's edit lock, `crate::edit_lock`).
/// Another program's write between this one's and its putting back would be undone, and a file this write made and
/// another then wrote would be taken away.
///
/// # Errors
/// The file could not be opened or made, or `data` did not all land (the file then as it was, or the error says what
/// could not be put back or taken away).
pub fn write_file_in_place(path: &Path, data: &[u8]) -> std::io::Result<()> {
    write_file_in_place_by(path, data, open_in_place)
}

/// [`write_file_in_place`] with the file opened by `open` ([`open_in_place`]'s arguments): a test's file that fails.
///
/// # Errors
/// As [`write_file_in_place`].
pub fn write_file_in_place_by<F: InPlace>(
    path: &Path,
    data: &[u8],
    mut open: impl FnMut(&Path, bool) -> std::io::Result<F>,
) -> std::io::Result<()> {
    // (the file there opened first, never asked to be made. Made by this write only when it was not there, as the open
    // that made it says, never a look before it, which another program's file made in between would make wrong; one
    // made in between is opened as theirs. A link whose target is not there is neither: its target is made)
    let mut at = path.to_path_buf();
    let mut hops = 0;
    let (mut f, made) = loop {
        match open(&at, false) {
            Ok(f) => break (f, false),
            Err(e) if e.kind() != std::io::ErrorKind::NotFound => return Err(e),
            Err(_) => {}
        }
        match open(&at, true) {
            Ok(f) => break (f, true),
            Err(e) if e.kind() != std::io::ErrorKind::AlreadyExists => return Err(e),
            Err(_) => {}
        }
        match std::fs::symlink_metadata(&at) {
            Ok(m) if m.file_type().is_symlink() && hops < LINK_HOPS => {
                let to = std::fs::read_link(&at)?;
                // (a relative target is the link's folder's; an absolute one replaces it)
                at = at.parent().map_or_else(|| to.clone(), |d| d.join(&to));
                hops += 1;
            }
            _ => break (open(&at, false)?, false),
        }
    };
    let Err(e) = replace_in_place(&mut f, data) else { return Ok(()) };
    // (a file this write made goes again: no empty one is left where there was none)
    drop(f);
    if made
        && let Err(gone) = std::fs::remove_file(&at)
        && gone.kind() != std::io::ErrorKind::NotFound
    {
        return Err(std::io::Error::new(
            e.kind(),
            format!("{e}; the file this write made could not be taken away ({gone}): part of it may be left"),
        ));
    }
    Err(e)
}
