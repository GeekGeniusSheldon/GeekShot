//! The input recordings (`host/input_movie.c`): what is recorded or played now, the recordings folder's files, and a
//! recording or a playback started or stopped. What the Insert menu's Play recording page reads and does.

/// `HosInputMovieStatus` (`host/input_movie.h`).
/// What is recorded or played now.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Status {
    /// 0 nothing, 1 recording, 2 playing.
    pub mode: i32,
    /// The recording or the playback has started (Link's first update reached).
    pub started: bool,
    /// The playback waits on a load.
    pub held: bool,
    /// The playback went its own way: nothing is put back since.
    pub diverged: bool,
    /// The frame it is at.
    pub frame: u32,
    /// A playback's last frame.
    pub end: u32,
    /// The corrections a playback made.
    pub syncs: u32,
    /// Its largest, in metres.
    pub largest: f32,
    /// The file recorded or played; with nothing, the last recording made (`""` none).
    pub path: String,
    /// Why the last playback was given up before its start, or did not end cleanly (`""` none).
    pub why: String,
    /// How the last playback ended, kept from its end until the next play starts (`None`: none ended since).
    pub last: Option<Ended>,
}

/// How a playback ended (`host/input_movie.c`'s `movie_last`), as it stood at its end.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Ended {
    /// It played to its file's end and never diverged.
    pub clean: bool,
    /// It went its own way.
    pub diverged: bool,
    /// The frame it ended at.
    pub frame: u32,
    /// Its last frame.
    pub end: u32,
    /// The corrections it made.
    pub syncs: u32,
}

/// The most bytes a played file's path has (`host/input_movie.c`'s `S.path`, its NUL apart).
pub const PATH_MAX: usize = 1023;

/// Mode: recording.
pub const RECORDING: i32 = 1;
/// Mode: playing.
pub const PLAYING: i32 = 2;

fn text_of(b: &[u8]) -> String {
    let end = b.iter().position(|&c| c == 0).unwrap_or(b.len());
    String::from_utf8_lossy(&b[..end]).into_owned()
}

impl From<&crate::ffi::HosInputMovieStatus> for Status {
    fn from(r: &crate::ffi::HosInputMovieStatus) -> Self {
        Self {
            mode: r.mode,
            started: r.started != 0,
            held: r.held != 0,
            diverged: r.diverged != 0,
            frame: r.frame,
            end: r.end,
            syncs: r.syncs,
            largest: r.largest,
            path: text_of(&r.path),
            why: text_of(&r.why),
            last: (r.last_over != 0).then_some(Ended {
                clean: r.last_clean != 0,
                diverged: r.last_diverged != 0,
                frame: r.last_frame,
                end: r.last_end,
                syncs: r.last_syncs,
            }),
        }
    }
}

/// What is recorded or played now.
#[must_use]
pub fn status() -> Status {
    let mut raw = std::mem::MaybeUninit::<crate::ffi::HosInputMovieStatus>::zeroed();
    // SAFETY: the host fills a whole HosInputMovieStatus; zeroed first, so every byte is set either way.
    unsafe {
        crate::host::hos_input_movie_status(raw.as_mut_ptr());
        Status::from(&raw.assume_init())
    }
}

/// The `i`-th newest of the recordings folder's files (its path), `None` past the last.
#[must_use]
pub fn recording_at(i: usize) -> Option<String> {
    let i = i32::try_from(i).ok()?;
    let mut out = [0u8; 1024];
    // SAFETY: out is `out.len()` bytes the host writes a NUL-ended path into.
    let found = unsafe { crate::host::hos_input_recording_at(i, out.as_mut_ptr().cast(), out.len()) } != 0;
    found.then(|| text_of(&out))
}

/// A recording to the player's recordings folder started from Link's next update (`start`), or the one under way
/// stopped. False: something is recorded or played already.
pub fn record(start: bool) -> bool {
    // SAFETY: the host's own entries; a NULL path is the folder's new file.
    unsafe {
        if start {
            return crate::host::hos_input_record_start(std::ptr::null(), 0) != 0;
        }
        crate::host::hos_input_record_stop();
    }
    true
}

/// A playback started (`path`: that file; `None` the last recording), putting Link back every `sync` updates (0
/// never), or the one under way stopped (`start` false). 1 playing, 0 busy, -1 no such recording, -2 it starts on a map
/// no teleport goes to; a stop is always 1.
pub fn play(start: bool, sync: i32, path: Option<&str>) -> i32 {
    if !start {
        // SAFETY: the host's own entry.
        unsafe { crate::host::hos_input_play_stop() };
        return 1;
    }
    if path.is_some_and(|p| p.len() > PATH_MAX) {
        return -1;
    }
    let path = match path.map(std::ffi::CString::new) {
        Some(Ok(p)) => Some(p),
        Some(Err(_)) => return -1,
        None => None,
    };
    // SAFETY: the path lives for the call, NULL the last recording.
    unsafe { crate::host::hos_input_play_start(path.as_ref().map_or(std::ptr::null(), |p| p.as_ptr()), sync, 1.0) }
}

/// A playback of `path` in Follow, whatever `HOS_INPUT_VERIFY` says (the benchmark's route): Link pinned to the
/// recording by the game clock's time. It stops at its start, said in the log, when Follow cannot be had (a build
/// without the game clock). The answers of [`play`].
pub fn play_follow(path: &str) -> i32 {
    if path.len() > PATH_MAX {
        return -1;
    }
    let Ok(path) = std::ffi::CString::new(path) else { return -1 };
    // SAFETY: the path lives for the call.
    unsafe { crate::host::hos_input_play_follow(path.as_ptr()) }
}

/// (the stand-in host) The recordings a test gives, and what was asked of them.
#[cfg(feature = "fake")]
pub mod fake {
    use std::cell::RefCell;

    use super::Status;

    pub(crate) struct Movies {
        pub(crate) status: Status,
        pub(crate) files: Vec<String>,
        pub(crate) asked: Vec<String>,
        pub(crate) play_answer: i32,
    }

    impl Default for Movies {
        fn default() -> Self {
            Self { status: Status::default(), files: Vec::new(), asked: Vec::new(), play_answer: 1 }
        }
    }

    thread_local! {
        static MOVIES: RefCell<Movies> = RefCell::new(Movies::default());
    }

    pub(crate) fn with<R>(f: impl FnOnce(&mut Movies) -> R) -> R {
        MOVIES.with(|m| f(&mut m.borrow_mut()))
    }

    /// Nothing recorded or played, no files.
    pub fn reset() {
        with(|m| *m = Movies::default());
    }

    /// What is recorded or played now.
    pub fn set_status(s: Status) {
        with(|m| m.status = s);
    }

    /// The recordings folder's files, newest first.
    pub fn set_files(files: Vec<String>) {
        with(|m| m.files = files);
    }

    /// What a playback's start answers (1 playing, 0 busy, -1 none, -2 no teleport).
    pub fn set_play_answer(r: i32) {
        with(|m| m.play_answer = r);
    }

    /// What was asked since the last look (`record 1`, `play <path> <sync>`, `play last <sync>`, `stop`), taken.
    #[must_use]
    pub fn take_asked() -> Vec<String> {
        with(|m| std::mem::take(&mut m.asked))
    }
}
