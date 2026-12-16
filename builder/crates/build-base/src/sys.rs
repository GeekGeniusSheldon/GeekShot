//! What only the system can tell or do for [`crate::fsx`]: a file's copy-on-write clone, a file removed when the PC
//! restarts (Windows, for an administrator), a file's identity (Windows).

/// `to` (an empty file) made a copy-on-write clone of `from` (Linux's FICLONE: Btrfs, XFS, bcachefs): whether it was.
/// Elsewhere false (the caller copies the bytes).
#[cfg(target_os = "linux")]
#[allow(unsafe_code)]
pub(crate) fn reflink(from: &std::fs::File, to: &std::fs::File) -> bool {
    use std::os::fd::AsRawFd;
    // SAFETY: both are open files of this process; FICLONE reads the source's descriptor and nothing else.
    unsafe { libc::ioctl(to.as_raw_fd(), libc::FICLONE, from.as_raw_fd()) == 0 }
}

/// `to` made a copy-on-write clone of `from`: not on this system (false).
#[cfg(not(target_os = "linux"))]
pub(crate) fn reflink(_: &std::fs::File, _: &std::fs::File) -> bool {
    false
}

/// Windows: `path` (a file a running program holds) marked to be removed when the PC restarts: whether Windows took
/// it. Windows keeps that list in the machine's registry, so it takes it only from an administrator; a player's build
/// gets false, and the next build removes the file instead. Nothing to do elsewhere (a held file can be removed
/// there): false.
#[cfg(windows)]
#[allow(unsafe_code)]
pub(crate) fn delete_at_restart(path: &std::path::Path) -> bool {
    use std::os::windows::ffi::OsStrExt;
    let wide: Vec<u16> = path.as_os_str().encode_wide().chain([0]).collect();
    // SAFETY: `wide` is a NUL-terminated path that outlives the call; a null target asks for a removal.
    let taken = unsafe {
        windows_sys::Win32::Storage::FileSystem::MoveFileExW(
            wide.as_ptr(),
            std::ptr::null(),
            windows_sys::Win32::Storage::FileSystem::MOVEFILE_DELAY_UNTIL_REBOOT,
        )
    };
    taken != 0
}

/// A file removed when the PC restarts: not on this system (false).
#[cfg(not(windows))]
pub(crate) fn delete_at_restart(_path: &std::path::Path) -> bool {
    false
}

/// The file's volume serial and file id, following links; none if unreadable or either identifier is zero.
#[cfg(windows)]
#[allow(unsafe_code)]
pub(crate) fn file_id(p: &std::path::Path) -> Option<(u64, [u8; 16])> {
    use std::os::windows::fs::OpenOptionsExt;
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::Storage::FileSystem::{
        FILE_FLAG_BACKUP_SEMANTICS, FILE_ID_INFO, FileIdInfo, GetFileInformationByHandleEx,
    };
    // (no access asked: reading the id needs none, and a file another program has open still opens; a folder opens
    // with backup semantics)
    let f = std::fs::OpenOptions::new().access_mode(0).custom_flags(FILE_FLAG_BACKUP_SEMANTICS).open(p).ok()?;
    // SAFETY: FILE_ID_INFO is plain data, valid all zero.
    let mut info: FILE_ID_INFO = unsafe { std::mem::zeroed() };
    // SAFETY: the handle is the open file's, and info is a FILE_ID_INFO of the size given.
    let ok = unsafe {
        GetFileInformationByHandleEx(
            f.as_raw_handle() as _,
            FileIdInfo,
            std::ptr::from_mut(&mut info).cast(),
            std::mem::size_of::<FILE_ID_INFO>() as u32,
        )
    };
    (ok != 0 && info.VolumeSerialNumber != 0 && info.FileId.Identifier != [0; 16])
        .then_some((info.VolumeSerialNumber, info.FileId.Identifier))
}
