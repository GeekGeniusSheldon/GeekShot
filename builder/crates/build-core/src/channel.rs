//! The link between the builder and the game it starts (docs/dev/reference/build.md, "The game's channel to its
//! builder"), whose game end only that one child inherits. Every message on it is a [`crate::frame`]:
//! [`frame::BUILDER_JSON`] frames, the game's plain and the builder's with [`frame::REPLY`].
//!
//! - **Linux**: one `AF_UNIX` `SOCK_SEQPACKET` socket pair. One datagram is one frame, and an fd may travel beside it
//!   ([`send_with_fd`], [`recv_with_fd`]: `SCM_RIGHTS`). [`ENV`] is `<fd>`.
//! - **Windows**: two anonymous pipes, one each way, byte streams a frame is read from as its header then its payload.
//!   [`ENV`] is `<read>,<write>`, the game's read end of the builder's replies and its write end of its requests, as
//!   handle values. (Not one duplex pipe: a synchronous handle serialises its I/O, so the reader thread waiting on it
//!   would hold back every write on the same end; a duplex pipe needs overlapped I/O in the builder, the C client and
//!   the game's Rust client alike. Handles go to the game by `DuplicateHandle` from the builder, the parent, not beside
//!   a frame, so one pipe would carry nothing two do not.)
//! - The builder's ends ([`ServerEnd`]) are close-on-exec (Linux) and non-inheritable (Windows): nothing the builder
//!   starts has them, the game's own start aside.
//! - The game's ends ([`ChildEnd`]) are made inheritable by [`ChildEnd::prepare`] for the one command given: Linux, in
//!   the child after the fork (`pre_exec`), so no other child, started at the same time or after, has them; Windows,
//!   marked inheritable until [`ChildEnd`] is dropped (std's `Command` has no handle list on a stable compiler, so a
//!   program started in that moment would inherit them too: the builder starts nothing else while it starts the game).
//! - The game makes its ends close-on-exec / non-inheritable at its start (host/builder_channel.c's `bc_claim`, called
//!   by hos_main.c after the hand-over), so what it starts has none.

use crate::frame;
use std::fs::File;

/// The environment variable the game is given its ends in (host/builder_channel.h's `LONGSHOT_BUILDER_CHANNEL`).
pub const ENV: &str = "LONGSHOT_BUILDER_CHANNEL";

/// The builder's ends: requests come in on `reader`, replies and events go out on `writer` (Linux: the one socket,
/// twice).
#[derive(Debug)]
pub struct ServerEnd {
    /// What the game wrote.
    pub reader: File,
    /// What the builder says.
    pub writer: File,
}

/// The game's ends, until it is started: drop this once it is (the builder's copies close then, so the game's end
/// closing is seen as the end of the stream).
#[derive(Debug)]
pub struct ChildEnd {
    /// Linux: the game's socket.
    #[cfg(unix)]
    sock: std::os::fd::OwnedFd,
    /// Windows: the game's read end (the builder's replies).
    #[cfg(windows)]
    read: std::os::windows::io::OwnedHandle,
    /// Windows: the game's write end (its requests).
    #[cfg(windows)]
    write: std::os::windows::io::OwnedHandle,
}

/// (longshot, macOS) A message-preserving socket pair into `sv`, close-on-exec: SOCK_SEQPACKET with SOCK_CLOEXEC where
/// the system has them; on macOS, which has neither for AF_UNIX, a datagram pair with its buffers raised so a frame of
/// RECV_CAP fits, close-on-exec set after. 0 or -1 as socketpair.
#[cfg(unix)]
#[allow(unsafe_code)]
pub fn message_socketpair(sv: &mut [libc::c_int; 2]) -> libc::c_int {
    #[cfg(not(target_os = "macos"))]
    // SAFETY: a plain call writing two descriptors into `sv`.
    return unsafe { libc::socketpair(libc::AF_UNIX, libc::SOCK_SEQPACKET | libc::SOCK_CLOEXEC, 0, sv.as_mut_ptr()) };
    #[cfg(target_os = "macos")]
    // SAFETY: plain calls on the two descriptors just made.
    unsafe {
        if libc::socketpair(libc::AF_UNIX, libc::SOCK_DGRAM, 0, sv.as_mut_ptr()) != 0 {
            return -1;
        }
        let size: libc::c_int = 4 << 20;
        // (a frame and its control message must fit one datagram: the sizes the system kept are checked, and a pair
        // too small for one is refused)
        let need = (crate::frame::RECV_CAP + 1024) as libc::c_int;
        let mut fits = true;
        for &fd in sv.iter() {
            libc::fcntl(fd, libc::F_SETFD, libc::FD_CLOEXEC);
            for opt in [libc::SO_SNDBUF, libc::SO_RCVBUF] {
                libc::setsockopt(
                    fd,
                    libc::SOL_SOCKET,
                    opt,
                    (&raw const size).cast(),
                    std::mem::size_of_val(&size) as _,
                );
                let (mut got, mut len): (libc::c_int, libc::socklen_t) = (0, std::mem::size_of::<libc::c_int>() as _);
                if libc::getsockopt(fd, libc::SOL_SOCKET, opt, (&raw mut got).cast(), &raw mut len) != 0 || got < need {
                    fits = false;
                }
            }
        }
        if !fits {
            libc::close(sv[0]);
            libc::close(sv[1]);
            sv[0] = -1;
            sv[1] = -1;
            *libc::__error() = libc::ENOBUFS;
            return -1;
        }
        0
    }
}

/// (longshot, macOS) The game channel's socket pair into `sv`, close-on-exec: Linux, [`message_socketpair`]'s; macOS,
/// a SOCK_STREAM pair read with [`frame::STREAM`]'s framing (a datagram pair has no end when the peer goes, and a
/// frame is bounded by its buffers), SO_NOSIGPIPE set. 0 or -1 as socketpair.
#[cfg(unix)]
#[allow(unsafe_code)]
pub fn channel_socketpair(sv: &mut [libc::c_int; 2]) -> libc::c_int {
    #[cfg(not(target_os = "macos"))]
    return message_socketpair(sv);
    #[cfg(target_os = "macos")]
    // SAFETY: plain calls on the two descriptors just made.
    unsafe {
        if libc::socketpair(libc::AF_UNIX, libc::SOCK_STREAM, 0, sv.as_mut_ptr()) != 0 {
            return -1;
        }
        let on: libc::c_int = 1;
        for &fd in sv.iter() {
            libc::fcntl(fd, libc::F_SETFD, libc::FD_CLOEXEC);
            libc::setsockopt(
                fd,
                libc::SOL_SOCKET,
                libc::SO_NOSIGPIPE,
                (&raw const on).cast(),
                std::mem::size_of_val(&on) as _,
            );
        }
        0
    }
}

/// A new pair.
#[cfg(unix)]
#[allow(unsafe_code)]
pub fn open() -> std::io::Result<(ServerEnd, ChildEnd)> {
    use std::os::fd::{FromRawFd, OwnedFd};
    let mut sv = [-1; 2];
    // SAFETY: a plain call writing two descriptors into `sv`, each owned below once it succeeded.
    if channel_socketpair(&mut sv) != 0 {
        return Err(std::io::Error::last_os_error());
    }
    // SAFETY: both descriptors are new and owned by nothing else.
    let (ours, theirs) = unsafe { (OwnedFd::from_raw_fd(sv[0]), OwnedFd::from_raw_fd(sv[1])) };
    let reader = File::from(ours);
    let writer = reader.try_clone()?;
    Ok((ServerEnd { reader, writer }, ChildEnd { sock: theirs }))
}

/// A new pair.
#[cfg(windows)]
pub fn open() -> std::io::Result<(ServerEnd, ChildEnd)> {
    use std::os::windows::io::OwnedHandle;
    let (their_read, our_writer) = std::io::pipe()?;
    let (our_reader, their_write) = std::io::pipe()?;
    Ok((
        ServerEnd {
            reader: File::from(OwnedHandle::from(our_reader)),
            writer: File::from(OwnedHandle::from(our_writer)),
        },
        ChildEnd { read: their_read.into(), write: their_write.into() },
    ))
}
/// What the builder decided for the game it starts, said in `hello`'s reply (`result.start`, [`Start::json`]): the
/// game uses these and works none of them out again (docs/dev/reference/build.md, "The game's channel to its
/// builder"). The settings file is filled when the channel is made ([`Start::of`]); the sandbox's parts when it starts
/// the game (crate::sandbox_linux, crate::sandbox_windows), before the game can say `hello`.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Start {
    /// The settings file (crate::settings_folder, its folder made and its one-time moves and carry done; the sandbox's
    /// plan takes it from here too); `None`: none could be chosen (no working folder).
    pub settings: Option<std::path::PathBuf>,
    /// The user folder (crate::user_folder: an older build's `user/` moved into it first), every start but the shader
    /// preparation's; the sandbox's plans serve this one.
    pub user: Option<std::path::PathBuf>,
    /// The save folder: the profile's `saves/`, made and tried (crate::user_folder::saves_of); `None`: the user
    /// folder's.
    pub saves: Option<std::path::PathBuf>,
    /// Why the profile's save folder cannot be used: the game says it and does not start (never the user folder's
    /// saves, which may be another profile's).
    pub saves_refused: Option<String>,
    /// What the builder did choosing them (a move of the saves), for the game's log.
    pub said: Vec<String>,
    /// The builder's sandbox lines, for the game's log (Windows: what it did, and a partial confinement's warning).
    pub note: Vec<String>,
    /// Windows: what the confined game must read before it starts (each a folder, listed, or a file, read).
    pub needs: Vec<String>,
    /// Linux: the Landlock ABI the builder confined the game with (0: not confined by the builder). The game takes it
    /// only with the kernel's word (the root folder refused, host/sandbox_linux.c).
    pub landlock: i32,
    /// Linux: what became of the private folders below ABI 9, `(status, errno)` (crate::private_folders; host/sandbox_plan.h
    /// `SBX_PRIVATE_*`), for the held reason alone: the game reads /proc/self/mountinfo itself. `None`: not confined.
    pub private: Option<(i32, i32)>,
}

impl Start {
    /// The start of the game `cmd` starts as the channel knows it before the sandbox: its settings file chosen (its
    /// folder made and its moves and carry done: crate::settings_folder::for_command), its user folder (an older
    /// build's moved in) and its save folder (crate::user_folder).
    #[must_use]
    pub fn of(cmd: &std::process::Command) -> Start {
        let builder_cwd = std::env::current_dir().unwrap_or_default();
        let cwd = cmd.get_current_dir().map_or_else(|| builder_cwd.clone(), |d| builder_cwd.join(d));
        let get = |k: &str| match cmd.get_envs().find(|(n, _)| *n == k) {
            Some((_, v)) => v.map(std::ffi::OsStr::to_owned),
            None => std::env::var_os(k),
        };
        let args: Vec<std::ffi::OsString> = cmd.get_args().map(std::ffi::OsStr::to_owned).collect();
        let mut said = Vec::new();
        let user =
            crate::user_folder::user_of(std::path::Path::new(cmd.get_program()), &args, &cwd, &get, true, &mut said);
        let prepare = user.is_none();
        let (saves, saves_refused) = match crate::user_folder::saves_of(&get) {
            _ if prepare => (None, None),
            Ok(s) => (s, None),
            Err(e) => (None, Some(e)),
        };
        Start {
            settings: crate::settings_folder::for_command(cmd),
            user,
            saves,
            saves_refused,
            said,
            ..Start::default()
        }
    }

    /// `hello`'s `result.start`: the fields that say something (an empty list, a 0 ABI, a `None` left out).
    #[must_use]
    pub fn json(&self) -> serde_json::Value {
        let mut o = serde_json::Map::new();
        if let Some(s) = &self.settings {
            o.insert("settings".into(), path_json(s));
        }
        if let Some(u) = &self.user {
            o.insert("user".into(), path_json(u));
        }
        if let Some(s) = &self.saves {
            o.insert("saves".into(), path_json(s));
        }
        if let Some(r) = &self.saves_refused {
            o.insert("saves_refused".into(), r.clone().into());
        }
        let note: Vec<String> = self.said.iter().chain(&self.note).cloned().collect();
        if !note.is_empty() {
            o.insert("note".into(), note.into());
        }
        if !self.needs.is_empty() {
            o.insert("needs".into(), self.needs.clone().into());
        }
        if self.landlock > 0 {
            o.insert("landlock".into(), self.landlock.into());
        }
        if let Some((status, err)) = self.private {
            o.insert("private".into(), serde_json::json!([status, err]));
        }
        serde_json::Value::Object(o)
    }
}

/// A path as `hello` says it: a string when it is UTF-8, else (Linux, a path of other bytes) the array of its bytes,
/// never left out.
fn path_json(p: &std::path::Path) -> serde_json::Value {
    if let Some(s) = p.to_str() {
        return s.into();
    }
    #[cfg(unix)]
    let bytes = std::os::unix::ffi::OsStrExt::as_bytes(p.as_os_str()).to_vec();
    #[cfg(not(unix))]
    let bytes = p.to_string_lossy().into_owned().into_bytes();
    bytes.into()
}

/// [`Start`] shared by the caller that starts the game (its sandbox fills its part) and the channel that says it.
pub type SharedStart = std::sync::Arc<std::sync::Mutex<Start>>;

/// A channel for a start of the game that asks the builder nothing (the build's shader preparation alone:
/// `longshot-builder game` serves a play's channel): the game runs only with one (host/hos_main.c's
/// `started_by_builder`). `hello` is answered with the [`Start`] (the settings file: the preparation reads its
/// `compile_shaders=`), every other op is
/// `unknown_op`, on a thread of its own until the game's end closes. Drop the [`ChildEnd`] once the game is started.
///
/// The control bridge's endpoint is the builder's here too ([`crate::control`]): with `HOS_CONTROL` the builder listens
/// once the game said hello and hands it each client (`passed.pid`: the game's, set by the caller once it is started,
/// for Windows' handle).
pub fn hello_only(cmd: &mut std::process::Command, passed: &Passed) -> std::io::Result<ChildEnd> {
    let (server, child) = open()?;
    child.prepare(cmd);
    // (the game's environment finished first: its switches, from which the bridge's endpoint is read)
    crate::game_env::apply_said(cmd);
    *passed.start.lock().unwrap_or_else(std::sync::PoisonError::into_inner) = Start::of(cmd);
    let control = crate::control::take_over(cmd);
    let passed = passed.clone();
    std::thread::Builder::new().name("game-channel".into()).spawn(move || answer_hello(server, control, passed))?;
    Ok(child)
}

/// A control bridge client handed to the game on `writer` (`{"event":"control_client"}`: Linux the socket beside the
/// frame, Windows its handle duplicated into the game `pid`): whether it went.
pub fn give_control_client(writer: &std::sync::Mutex<File>, client: &crate::control::Client, pid: u32) -> bool {
    #[cfg_attr(unix, allow(unused_mut))]
    let mut w = writer.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    #[cfg(unix)]
    {
        use std::os::fd::AsFd;
        let _ = pid;
        let msg = serde_json::json!({"event": "control_client"}).to_string();
        let Some(f) = frame::put(frame::BUILDER_JSON | frame::REPLY, 0, msg.as_bytes()) else { return false };
        send_with_fd(w.as_fd(), &f, Some(client.as_fd())).is_ok()
    }
    #[cfg(windows)]
    {
        let Some(h) = crate::control::into_game(client, pid) else { return false };
        let msg = serde_json::json!({"event": "control_client", "handle": h}).to_string();
        frame::write_message(&mut *w, frame::BUILDER_JSON | frame::REPLY, msg.as_bytes()).is_ok()
    }
}

/// [`hello_only`]'s answers, until the game's end closes or breaks the framing.
fn answer_hello(server: ServerEnd, control: Option<std::path::PathBuf>, passed: Passed) {
    let ServerEnd { reader, writer } = server;
    let writer = std::sync::Arc::new(std::sync::Mutex::new(writer));
    let done = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
    let mut control = control;
    let mut reader = frame::MessageReader::new(reader, false);
    while let Ok(Some(msg)) = reader.next_message() {
        let Ok(req) = serde_json::from_slice::<serde_json::Value>(&msg) else { break };
        let id = req.get("id").cloned().unwrap_or(serde_json::Value::Null);
        let hello = req.get("op").and_then(|o| o.as_str()) == Some("hello");
        if hello && let Some(path) = control.take() {
            let (w, d, p) = (writer.clone(), done.clone(), passed.clone());
            let take = move |c: crate::control::Client| {
                if !give_control_client(&w, &c, p.pid.load(std::sync::atomic::Ordering::SeqCst)) {
                    eprintln!("control: a client could not be handed to the game");
                }
            };
            match crate::control::start(&path, move || d.load(std::sync::atomic::Ordering::SeqCst), take) {
                Ok(()) => eprintln!("control: the builder listens at {} for the game", path.display()),
                Err(why) => eprintln!("control: {why}: the game has no control bridge"),
            }
        }
        let reply = if hello {
            let start = passed.start.lock().unwrap_or_else(std::sync::PoisonError::into_inner).json();
            serde_json::json!({"id": id, "ok": true, "result": {"v": VERSION, "ops": ["hello"], "start": start}})
        } else {
            serde_json::json!({"id": id, "ok": false, "code": "unknown_op", "text": "this run of the game is served nothing"})
        };
        let reply = reply.to_string();
        let mut w = writer.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        if frame::write_message(&mut *w, frame::BUILDER_JSON | frame::REPLY, reply.as_bytes()).is_err() {
            break;
        }
    }
    done.store(true, std::sync::atomic::Ordering::SeqCst);
}

/// How long [`write_message_datagram`] retries a full macOS datagram pair (the host's ENGINE_SEND_WAIT_MS).
pub const DATAGRAM_SEND_WAIT: std::time::Duration = std::time::Duration::from_secs(10);

/// One frame written whole on a [`message_socketpair`] end. On macOS the pair is SOCK_DGRAM, and a full one refuses a
/// datagram at once with ENOBUFS rather than blocking: retried briefly, up to [`DATAGRAM_SEND_WAIT`], as a full buffer.
pub fn write_message_datagram(w: &mut impl std::io::Write, frame: &[u8]) -> std::io::Result<()> {
    #[cfg(target_os = "macos")]
    {
        let until = std::time::Instant::now() + DATAGRAM_SEND_WAIT;
        loop {
            match w.write_all(frame) {
                Err(e) if e.raw_os_error() == Some(libc::ENOBUFS) && std::time::Instant::now() < until => {
                    std::thread::sleep(std::time::Duration::from_millis(1));
                }
                r => return r,
            }
        }
    }
    #[cfg(not(target_os = "macos"))]
    w.write_all(frame)
}

/// The protocol's version (build_driver::channel::VERSION's).
pub const VERSION: u64 = 2;

/// One frame (a whole one, [`frame::put`]'s) sent on `sock` with `fd` beside it (`SCM_RIGHTS`) when there is one.
#[cfg(unix)]
#[allow(unsafe_code)]
pub fn send_with_fd(
    sock: std::os::fd::BorrowedFd<'_>,
    frame: &[u8],
    fd: Option<std::os::fd::BorrowedFd<'_>>,
) -> std::io::Result<()> {
    use std::os::fd::AsRawFd;
    let mut iov = libc::iovec { iov_base: frame.as_ptr() as *mut libc::c_void, iov_len: frame.len() };
    // (room for one descriptor's control message, aligned as cmsghdr wants)
    let mut ctl = [0u64; 4];
    // SAFETY: a zeroed msghdr is a valid empty one; every pointer set below outlives the sendmsg call.
    let mut m: libc::msghdr = unsafe { std::mem::zeroed() };
    m.msg_iov = &raw mut iov;
    m.msg_iovlen = 1;
    if let Some(fd) = fd {
        // SAFETY: CMSG_SPACE of one int is a constant that fits in `ctl`; CMSG_FIRSTHDR of a msghdr whose control
        // buffer is `ctl` points into it, and CMSG_DATA after its header, both within `ctl`.
        unsafe {
            let space = libc::CMSG_SPACE(std::mem::size_of::<libc::c_int>() as u32) as usize;
            assert!(space <= std::mem::size_of_val(&ctl));
            m.msg_control = ctl.as_mut_ptr().cast();
            m.msg_controllen = space as _;
            let c = libc::CMSG_FIRSTHDR(&raw const m);
            (*c).cmsg_level = libc::SOL_SOCKET;
            (*c).cmsg_type = libc::SCM_RIGHTS;
            (*c).cmsg_len = libc::CMSG_LEN(std::mem::size_of::<libc::c_int>() as u32) as _;
            std::ptr::write_unaligned(libc::CMSG_DATA(c).cast::<libc::c_int>(), fd.as_raw_fd());
        }
    }
    loop {
        // SAFETY: `m` and what it points to are valid for the call.
        let w = unsafe { libc::sendmsg(sock.as_raw_fd(), &raw const m, libc::MSG_NOSIGNAL) };
        if w < 0 {
            let e = std::io::Error::last_os_error();
            if e.kind() == std::io::ErrorKind::Interrupted {
                continue;
            }
            return Err(e);
        }
        let w = w as usize;
        if w == frame.len() {
            return Ok(());
        }
        // (a stream may take part of it: the rest written after, the fd gone with the first part)
        if !frame::STREAM || w == 0 {
            return Err(std::io::ErrorKind::WriteZero.into());
        }
        let mut rest = &frame[w..];
        while !rest.is_empty() {
            // SAFETY: a plain send of bytes that outlive the call.
            let k = unsafe { libc::send(sock.as_raw_fd(), rest.as_ptr().cast(), rest.len(), libc::MSG_NOSIGNAL) };
            if k < 0 {
                let e = std::io::Error::last_os_error();
                if e.kind() == std::io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(e);
            }
            if k == 0 {
                return Err(std::io::ErrorKind::WriteZero.into());
            }
            rest = &rest[k as usize..];
        }
        return Ok(());
    }
}

/// What [`recv_with_fd`] took: the datagram's bytes in the buffer, whether it was cut, and the one fd beside it.
#[cfg(unix)]
#[derive(Debug)]
pub struct Received {
    /// The bytes read (0: the end).
    pub n: usize,
    /// The datagram, or what came beside it, was longer than the room for it, or more than one fd came: give it to
    /// [`frame::parse_builder`] as cut, which refuses it.
    pub truncated: bool,
    /// The descriptor beside it (close-on-exec), when one came alone. Any other is closed.
    pub fd: Option<std::os::fd::OwnedFd>,
}

/// One datagram from `sock` into `buf` (give it [`frame::RECV_CAP`] bytes), with the fd beside it.
#[cfg(unix)]
#[allow(unsafe_code)]
pub fn recv_with_fd(sock: std::os::fd::BorrowedFd<'_>, buf: &mut [u8]) -> std::io::Result<Received> {
    use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
    let mut iov = libc::iovec { iov_base: buf.as_mut_ptr().cast(), iov_len: buf.len() };
    let mut ctl = [0u64; 8];
    // SAFETY: a zeroed msghdr is a valid empty one; every pointer set below outlives the recvmsg call.
    let mut m: libc::msghdr = unsafe { std::mem::zeroed() };
    m.msg_iov = &raw mut iov;
    m.msg_iovlen = 1;
    m.msg_control = ctl.as_mut_ptr().cast();
    m.msg_controllen = std::mem::size_of_val(&ctl) as _;
    let n = loop {
        // SAFETY: as above.
        #[cfg(not(target_os = "macos"))]
        let n = unsafe { libc::recvmsg(sock.as_raw_fd(), &raw mut m, libc::MSG_CMSG_CLOEXEC) };
        #[cfg(target_os = "macos")] // (no MSG_CMSG_CLOEXEC: close-on-exec set on each fd received, below)
        let n = unsafe { libc::recvmsg(sock.as_raw_fd(), &raw mut m, 0) };
        if n >= 0 {
            break n as usize;
        }
        let e = std::io::Error::last_os_error();
        if e.kind() != std::io::ErrorKind::Interrupted {
            return Err(e);
        }
    };
    let mut fds: Vec<OwnedFd> = Vec::new();
    let mut other = false;
    // SAFETY: the control messages recvmsg wrote, walked with the kernel's macros within msg_controllen; each fd read
    // is a new descriptor of this process, owned once here.
    unsafe {
        let mut c = libc::CMSG_FIRSTHDR(&raw const m);
        while !c.is_null() {
            if (*c).cmsg_level == libc::SOL_SOCKET && (*c).cmsg_type == libc::SCM_RIGHTS {
                let bytes = (*c).cmsg_len as usize - libc::CMSG_LEN(0) as usize;
                let data = libc::CMSG_DATA(c).cast::<libc::c_int>();
                for i in 0..bytes / std::mem::size_of::<libc::c_int>() {
                    let fd = std::ptr::read_unaligned(data.add(i));
                    #[cfg(target_os = "macos")]
                    libc::fcntl(fd, libc::F_SETFD, libc::FD_CLOEXEC);
                    fds.push(OwnedFd::from_raw_fd(fd));
                }
            } else {
                other = true;
            }
            c = libc::CMSG_NXTHDR(&raw const m, c);
        }
    }
    let cut = m.msg_flags & (libc::MSG_TRUNC | libc::MSG_CTRUNC) != 0 || (!frame::STREAM && n >= buf.len());
    let truncated = cut || other || fds.len() > 1;
    // (anything but one alone: all closed, as they drop)
    let fd = if fds.len() == 1 && !truncated { fds.pop() } else { None };
    Ok(Received { n, truncated, fd })
}

/// What the game handed the builder beside its requests, for the op that takes it (build_driver::game_ops's
/// `save_download`): Linux, the last fd that came beside a frame ([`PassReader`]); both, the game's process id (set
/// once it is started), which Windows' builder duplicates a handle the game names out of.
#[derive(Clone, Debug)]
pub struct Passed {
    /// The last fd that came beside a frame, taken by the op that wants one.
    #[cfg(unix)]
    pub fd: std::sync::Arc<std::sync::Mutex<Option<std::os::fd::OwnedFd>>>,
    /// The game's process id, 0 until it is started.
    pub pid: std::sync::Arc<std::sync::atomic::AtomicU32>,
    /// Linux: the builder's socket to the game (-1 none), for a message with an fd beside it ([`send_with_fd`]).
    #[cfg(unix)]
    pub out_fd: std::sync::Arc<std::sync::atomic::AtomicI32>,
    /// What the builder decided for this start, said in `hello`'s reply ([`Start`]).
    pub start: SharedStart,
}

// (derivable on Windows alone, where the descriptors are not there)
#[cfg_attr(windows, allow(clippy::derivable_impls))]
impl Default for Passed {
    fn default() -> Passed {
        Passed {
            #[cfg(unix)]
            fd: std::sync::Arc::default(),
            pid: std::sync::Arc::default(),
            #[cfg(unix)]
            out_fd: std::sync::Arc::new(std::sync::atomic::AtomicI32::new(-1)),
            start: SharedStart::default(),
        }
    }
}

impl Passed {
    /// The fd that came beside the last frame, taken (none: `None`).
    #[cfg(unix)]
    pub fn take_fd(&self) -> Option<std::os::fd::OwnedFd> {
        self.fd.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take()
    }
}

/// Linux: the builder's reading end as a [`std::io::Read`] whose datagrams' fds are kept in [`Passed::fd`] (one
/// read is one datagram, as the socket's own read; a later fd closes an earlier one no op took).
#[cfg(unix)]
pub struct PassReader {
    sock: File,
    passed: Passed,
}

#[cfg(unix)]
impl PassReader {
    /// `sock` (the [`ServerEnd`]'s reader) read with its fds kept in `passed`.
    pub fn new(sock: File, passed: Passed) -> PassReader {
        PassReader { sock, passed }
    }
}

#[cfg(unix)]
impl std::io::Read for PassReader {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        use std::os::fd::AsFd;
        let got = recv_with_fd(self.sock.as_fd(), buf)?;
        if got.truncated {
            return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "a datagram longer than a frame"));
        }
        if let Some(fd) = got.fd {
            *self.passed.fd.lock().unwrap_or_else(std::sync::PoisonError::into_inner) = Some(fd);
        }
        Ok(got.n)
    }
}

impl ChildEnd {
    /// The game's ends as files, read then write, for a game in this process (tests): Linux, the socket twice.
    pub fn into_files(self) -> std::io::Result<(File, File)> {
        #[cfg(unix)]
        {
            let f = File::from(self.sock);
            Ok((f.try_clone()?, f))
        }
        #[cfg(windows)]
        {
            Ok((File::from(self.read), File::from(self.write)))
        }
    }
}

#[cfg(unix)]
impl ChildEnd {
    /// The socket's number, as [`ENV`]'s value.
    pub fn env_value(&self) -> String {
        use std::os::fd::AsRawFd;
        self.sock.as_raw_fd().to_string()
    }

    /// `cmd` given [`ENV`], and this socket open in the process it starts, and no other.
    #[allow(unsafe_code)]
    pub fn prepare(&self, cmd: &mut std::process::Command) {
        use std::os::fd::AsRawFd;
        use std::os::unix::process::CommandExt;
        let fd = self.sock.as_raw_fd();
        cmd.env(ENV, self.env_value());
        // SAFETY: only fcntl runs in the child between fork and exec, which is async-signal-safe; it touches no memory
        // of the parent's.
        unsafe {
            cmd.pre_exec(move || {
                let flags = libc::fcntl(fd, libc::F_GETFD);
                if flags < 0 || libc::fcntl(fd, libc::F_SETFD, flags & !libc::FD_CLOEXEC) < 0 {
                    return Err(std::io::Error::last_os_error());
                }
                Ok(())
            });
        }
    }
}

#[cfg(windows)]
impl ChildEnd {
    /// The two handles' values, as [`ENV`]'s value.
    pub fn env_value(&self) -> String {
        use std::os::windows::io::AsRawHandle;
        format!("{},{}", self.read.as_raw_handle() as usize, self.write.as_raw_handle() as usize)
    }

    /// `cmd` given [`ENV`], and these two handles inheritable until `self` is dropped.
    #[allow(unsafe_code)]
    pub fn prepare(&self, cmd: &mut std::process::Command) {
        use std::os::windows::io::AsRawHandle;
        use windows_sys::Win32::Foundation::{HANDLE_FLAG_INHERIT, SetHandleInformation};
        cmd.env(ENV, self.env_value());
        for h in [&self.read, &self.write] {
            // SAFETY: a handle this value owns, open for as long as it lives.
            unsafe { SetHandleInformation(h.as_raw_handle(), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) };
        }
    }
}

#[cfg(all(test, unix))]
mod tests {
    use super::*;
    use std::os::fd::{AsFd, AsRawFd};
    use std::process::Command;

    /// What descriptor `fd` of this process is: its device and inode (a socket's own), so another descriptor with the
    /// same number is not taken for it.
    #[allow(unsafe_code, clippy::unnecessary_cast)] // (st_dev and st_ino differ in width by system)
    fn ident(fd: std::os::fd::BorrowedFd<'_>) -> (u64, u64) {
        // SAFETY: a zeroed stat is valid for fstat to fill; `fd` is open.
        let (r, st) = unsafe {
            let mut st: libc::stat = std::mem::zeroed();
            (libc::fstat(fd.as_raw_fd(), &raw mut st), st)
        };
        assert_eq!(r, 0);
        (st.st_dev as u64, st.st_ino as u64)
    }

    /// The inode of descriptor `fd` in a shell started with `cmd` (`ls -Lid /dev/fd/N`, the same on Linux and macOS),
    /// `None` where it has no such descriptor.
    fn inode_seen_by(cmd: &mut Command, fd: &str) -> Option<u64> {
        let out = cmd.args(["-c", &format!("ls -Lid /dev/fd/{fd} 2>/dev/null")]).output().unwrap();
        String::from_utf8_lossy(&out.stdout).split_whitespace().next().and_then(|w| w.parse().ok())
    }

    #[test]
    fn only_the_prepared_command_has_the_games_end() {
        let (_server, child) = open().unwrap();
        let fd = child.env_value();
        let ino = Some(ident(child.sock.as_fd()).1);
        // (a command nobody prepared: not it)
        assert_ne!(inode_seen_by(&mut Command::new("sh"), &fd), ino);
        // (the prepared one: it)
        let mut mine = Command::new("sh");
        child.prepare(&mut mine);
        assert_eq!(inode_seen_by(&mut mine, &fd), ino);
        // (and after it: another command still has not)
        assert_ne!(inode_seen_by(&mut Command::new("sh"), &fd), ino);
    }

    #[test]
    fn a_child_holds_the_socket_and_its_end_closes_when_it_ends() {
        let (server, child) = open().unwrap();
        // (a child that holds the socket a moment and ends; the builder's end then reads the end of the stream)
        let mut game = Command::new("sh");
        game.args(["-c", "test -n \"$LONGSHOT_BUILDER_CHANNEL\" && sleep 0.1"]);
        child.prepare(&mut game);
        let mut running = game.spawn().unwrap();
        drop(child);
        drop(server.writer);
        let mut reader = frame::MessageReader::new(server.reader, false);
        assert!(reader.next_message().unwrap().is_none());
        assert!(running.wait().unwrap().success());
    }

    #[test]
    fn a_start_says_only_what_was_decided() {
        assert_eq!(Start::default().json(), serde_json::json!({}));
        // (a path of bytes that are no UTF-8: its bytes, never dropped)
        let odd = Start {
            settings: Some(std::path::PathBuf::from(
                <std::ffi::OsString as std::os::unix::ffi::OsStringExt>::from_vec(b"/p/\xff/s.toml".to_vec()),
            )),
            ..Start::default()
        };
        assert_eq!(odd.json()["settings"], serde_json::json!(b"/p/\xff/s.toml".to_vec()));
        let s = Start {
            settings: Some("/p/settings/settings.toml".into()),
            user: Some(r"C:\Users\a\AppData\Roaming\Longshot".into()),
            note: vec!["sandbox: confined".into()],
            needs: vec![r"C:\Games\Longshot".into()],
            landlock: 9,
            private: Some((6, 1)),
            ..Start::default()
        };
        assert_eq!(
            s.json(),
            serde_json::json!({
                "settings": "/p/settings/settings.toml",
                "user": r"C:\Users\a\AppData\Roaming\Longshot",
                "note": ["sandbox: confined"],
                "needs": [r"C:\Games\Longshot"],
                "landlock": 9,
                "private": [6, 1],
            })
        );
    }

    #[test]
    fn hello_only_answers_hello_in_frames() {
        let (server, child) = open().unwrap();
        let mut game = File::from(child.sock);
        let passed = Passed::default();
        passed.start.lock().unwrap().settings = Some("/p/settings/settings.toml".into());
        std::thread::spawn(move || answer_hello(server, None, passed));
        let hello = br#"{"id":1,"op":"hello","v":2,"stamp":""}"#;
        frame::write_message(&mut game, frame::BUILDER_JSON, hello).unwrap();
        let mut from = frame::MessageReader::new(game.try_clone().unwrap(), true);
        let v: serde_json::Value = serde_json::from_slice(&from.next_message().unwrap().unwrap()).unwrap();
        assert_eq!((v["id"].as_u64(), v["ok"].as_bool(), v["result"]["v"].as_u64()), (Some(1), Some(true), Some(2)));
        assert_eq!(
            v["result"]["start"],
            serde_json::json!({"settings": "/p/settings/settings.toml"}),
            "what it decided"
        );
        frame::write_message(&mut game, frame::BUILDER_JSON, br#"{"id":2,"op":"profile"}"#).unwrap();
        let v: serde_json::Value = serde_json::from_slice(&from.next_message().unwrap().unwrap()).unwrap();
        assert_eq!(v["code"], "unknown_op");
        // (a frame that breaks the rules: the builder's end closes)
        std::io::Write::write_all(&mut game, &frame::put(frame::BUILDER_JSON | frame::REPLY, 0, b"{}").unwrap())
            .unwrap();
        assert!(from.next_message().unwrap().is_none());
    }

    /// Two descriptors beside one frame, as a hostile peer would send them.
    #[allow(unsafe_code)]
    fn send_two(sock: std::os::fd::BorrowedFd<'_>, frame: &[u8], fd: std::os::fd::BorrowedFd<'_>) -> isize {
        let raw = [fd.as_raw_fd(), fd.as_raw_fd()];
        let mut iov = libc::iovec { iov_base: frame.as_ptr() as *mut libc::c_void, iov_len: frame.len() };
        let mut ctl = [0u64; 4];
        // SAFETY: as send_with_fd, with two descriptors in a control buffer that holds them.
        unsafe {
            let mut m: libc::msghdr = std::mem::zeroed();
            m.msg_iov = &raw mut iov;
            m.msg_iovlen = 1;
            m.msg_control = ctl.as_mut_ptr().cast();
            m.msg_controllen = libc::CMSG_SPACE(8) as _;
            let c = libc::CMSG_FIRSTHDR(&raw const m);
            (*c).cmsg_level = libc::SOL_SOCKET;
            (*c).cmsg_type = libc::SCM_RIGHTS;
            (*c).cmsg_len = libc::CMSG_LEN(8) as _;
            std::ptr::copy_nonoverlapping(raw.as_ptr(), libc::CMSG_DATA(c).cast::<libc::c_int>(), 2);
            libc::sendmsg(sock.as_raw_fd(), &raw const m, 0)
        }
    }

    #[allow(unsafe_code)]
    fn cloexec(fd: std::os::fd::BorrowedFd<'_>) -> bool {
        // SAFETY: a plain query of an open descriptor.
        unsafe { libc::fcntl(fd.as_raw_fd(), libc::F_GETFD) & libc::FD_CLOEXEC != 0 }
    }

    /// macOS: a full datagram pair (ENOBUFS at once) waits for the reader rather than failing.
    #[cfg(target_os = "macos")]
    #[test]
    fn a_full_datagram_pair_waits_for_its_reader() {
        use std::io::Read;
        use std::os::fd::{FromRawFd, OwnedFd};
        let mut sv = [-1; 2];
        assert_eq!(message_socketpair(&mut sv), 0);
        // SAFETY: both new and owned by nothing else.
        #[allow(unsafe_code)]
        let (a, b) = unsafe { (OwnedFd::from_raw_fd(sv[0]), OwnedFd::from_raw_fd(sv[1])) };
        let (mut a, mut b) = (File::from(a), File::from(b));
        let frame = vec![7u8; 4096];
        let mut sent = 0usize;
        // (filled: the plain write fails with ENOBUFS)
        loop {
            match std::io::Write::write(&mut a, &frame) {
                Ok(_) => sent += 1,
                Err(e) => {
                    assert_eq!(e.raw_os_error(), Some(libc::ENOBUFS), "{e}");
                    break;
                }
            }
        }
        let reader = std::thread::spawn(move || {
            std::thread::sleep(std::time::Duration::from_millis(50));
            let mut buf = vec![0u8; 8192];
            for _ in 0..=sent {
                assert_eq!(b.read(&mut buf).unwrap(), 4096);
            }
        });
        write_message_datagram(&mut a, &frame).expect("waits for the reader");
        reader.join().unwrap();
    }

    #[test]
    fn an_fd_goes_beside_a_frame() {
        let (server, child) = open().unwrap();
        let file = File::open("/dev/null").unwrap();
        let f = frame::put(frame::BUILDER_JSON | frame::REPLY, 0, b"{\"event\":\"file\"}").unwrap();
        let mut buf = vec![0; frame::RECV_CAP];
        if !frame::STREAM {
            // (a datagram socket: one read, one frame, its fd beside it)
            send_with_fd(server.writer.as_fd(), &f, Some(file.as_fd())).unwrap();
            send_with_fd(server.writer.as_fd(), &f, None).unwrap();
            let got = recv_with_fd(child.sock.as_fd(), &mut buf).unwrap();
            assert!(!got.truncated);
            let parsed = frame::parse_builder(&buf[..got.n], got.truncated, true).unwrap();
            assert_eq!(parsed.payload, b"{\"event\":\"file\"}");
            let fd = got.fd.expect("the fd beside it");
            assert_ne!(fd.as_raw_fd(), file.as_raw_fd());
            assert_eq!(ident(fd.as_fd()), ident(file.as_fd()));
            assert!(cloexec(fd.as_fd()), "close-on-exec");
            let plain = recv_with_fd(child.sock.as_fd(), &mut buf).unwrap();
            assert!(plain.fd.is_none() && plain.n == f.len());
            // (a datagram longer than any frame: cut)
            std::io::Write::write_all(&mut &server.writer, &vec![0u8; frame::RECV_CAP + 100]).unwrap();
            assert!(recv_with_fd(child.sock.as_fd(), &mut buf).unwrap().truncated);
        }
        // (two beside one frame, either kind: neither kept, the read refused)
        assert_eq!(send_two(server.writer.as_fd(), &f, file.as_fd()), f.len() as isize);
        let got = recv_with_fd(child.sock.as_fd(), &mut buf).unwrap();
        assert!(got.truncated && got.fd.is_none());
        if !frame::STREAM {
            assert!(frame::parse_builder(&buf[..got.n], got.truncated, true).is_err());
        }
        drop(server);
        assert_eq!(recv_with_fd(child.sock.as_fd(), &mut buf).unwrap().n, 0, "the end");
    }

    /// The framed reader over [`PassReader`] on this system's channel (a stream on macOS: a read may hold part of a
    /// frame or two of them): split and adjoining frames, an fd beside one of them only, and it is the one kept.
    #[test]
    fn an_fd_beside_one_of_split_and_adjoining_frames_is_kept() {
        let payload = |i: u8| format!("{{\"n\":{i}}}").into_bytes();
        let frame_of = |i: u8| frame::put(frame::BUILDER_JSON | frame::REPLY, 0, &payload(i)).unwrap();
        let file = File::open("/dev/null").unwrap();
        // (which of three frames carries the fd, and whether the first is split across two writes)
        for (with, split) in [(0usize, false), (1, false), (2, false), (0, true), (1, true)] {
            let (server, child) = open().unwrap();
            let frames: Vec<Vec<u8>> = (0..3).map(frame_of).collect();
            let writer = server.writer.as_fd();
            for (i, f) in frames.iter().enumerate() {
                let fd = (i == with).then(|| file.as_fd());
                if split && i == 0 && frame::STREAM {
                    // (its header's first bytes, with the fd if it is this one's; then the rest, alone)
                    send_with_fd(writer, &f[..3], fd).unwrap();
                    send_with_fd(writer, &f[3..], None).unwrap();
                } else {
                    send_with_fd(writer, f, fd).unwrap();
                }
            }
            drop(server);
            let passed = Passed::default();
            let (game, _) = child.into_files().unwrap();
            let mut reader = frame::MessageReader::new(PassReader::new(game, passed.clone()), true);
            // (taken after each frame: the fd is there after its own frame only)
            for i in 0..3u8 {
                let at = format!("frame {i} (fd beside {with}, split {split})");
                assert_eq!(reader.next_message().unwrap(), Some(payload(i)), "{at}");
                match passed.take_fd() {
                    Some(fd) => {
                        assert_eq!(usize::from(i), with, "an fd after {at}");
                        assert_eq!(ident(fd.as_fd()), ident(file.as_fd()), "{at}");
                        assert!(cloexec(fd.as_fd()), "close-on-exec, {at}");
                    }
                    None => assert_ne!(usize::from(i), with, "no fd after {at}"),
                }
            }
            assert_eq!(reader.next_message().unwrap(), None, "the end");
            assert!(passed.take_fd().is_none(), "one fd, kept once");
        }
    }
}
