//! A connection's TCP socket: connected to the one address the rule checked (no lookup of its own, no proxy), within a
//! deadline and while the connection may be stopped, and read and written in short slices so a stop, a deadline or the
//! connection's own loop is never kept waiting on the network.

use std::io::{self, Read, Write};
use std::net::{IpAddr, SocketAddr, TcpStream};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use socket2::{Domain, Protocol, SockAddr, Socket, Type};

/// The slice a read or a write waits before it looks at the stop and the deadline again.
pub const SLICE: Duration = Duration::from_millis(50);

/// The error of an I/O given up because the connection is closing.
#[derive(Debug)]
pub struct Closing;

impl std::fmt::Display for Closing {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("the connection is closing")
    }
}
impl std::error::Error for Closing {}

/// Whether an I/O error is [`Closing`]'s.
pub fn is_closing(e: &io::Error) -> bool {
    e.get_ref().is_some_and(|i| i.is::<Closing>())
}

/// Whether an I/O error is a deadline's ([`io::ErrorKind::TimedOut`]).
pub fn is_timeout(e: &io::Error) -> bool {
    e.kind() == io::ErrorKind::TimedOut
}

fn closing() -> io::Error {
    io::Error::other(Closing)
}

fn slice_kind(e: &io::Error) -> bool {
    matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut | io::ErrorKind::Interrupted)
}

/// A TCP connection to `addr`, made within `deadline` while `stop` is not set. `hold` gets a handle of the socket as soon
/// as it is made, so a stop can shut it down (`conn_stop_locked`'s shutdown of a connect or a handshake that waits).
pub fn connect(
    addr: IpAddr,
    port: u16,
    deadline: Instant,
    stop: &AtomicBool,
    hold: &dyn Fn(Option<Socket>),
) -> io::Result<TcpStream> {
    let sa = SocketAddr::new(addr, port);
    let s = Socket::new(Domain::for_address(sa), Type::STREAM, Some(Protocol::TCP))?;
    s.set_nonblocking(true)?;
    hold(s.try_clone().ok());
    match s.connect(&SockAddr::from(sa)) {
        Ok(()) => {}
        Err(e) if e.kind() == io::ErrorKind::WouldBlock || e.raw_os_error() == Some(libc_einprogress()) => {}
        Err(e) => return Err(e),
    }
    // (a non-blocking connect looked at every 10 ms: connected once it has a peer, failed once it has an error)
    loop {
        if stop.load(Ordering::Acquire) {
            return Err(closing());
        }
        if let Some(e) = s.take_error()? {
            return Err(e);
        }
        if s.peer_addr().is_ok() {
            break;
        }
        if Instant::now() >= deadline {
            return Err(io::Error::new(io::ErrorKind::TimedOut, "no answer in time"));
        }
        std::thread::sleep(Duration::from_millis(10));
    }
    s.set_nonblocking(false)?;
    s.set_tcp_nodelay(true)?;
    s.set_read_timeout(Some(SLICE))?;
    s.set_write_timeout(Some(SLICE))?;
    Ok(s.into())
}

/// EINPROGRESS where the platform says it (Unix); a value no error has elsewhere.
fn libc_einprogress() -> i32 {
    if cfg!(target_os = "linux") {
        115
    } else if cfg!(unix) {
        36
    } else {
        // (Windows answers WSAEWOULDBLOCK, io::ErrorKind::WouldBlock)
        -1
    }
}

/// A connected socket read and written in slices: a read or a write gives up with [`Closing`] once `stop` is set (while
/// `stop_io`), with [`io::ErrorKind::TimedOut`] past `deadline`, and a read with [`io::ErrorKind::WouldBlock`] after one
/// idle slice while `yield_idle` (a WebSocket's loop, which then sends what waits).
pub struct Sock {
    tcp: TcpStream,
    stop: Arc<AtomicBool>,
    /// A stop ends a read or a write that waits.
    pub stop_io: bool,
    /// The whole I/O's deadline.
    pub deadline: Option<Instant>,
    /// A read that waited one slice says WouldBlock.
    pub yield_idle: bool,
}

impl Sock {
    /// A socket of [`connect`]'s.
    pub fn new(tcp: TcpStream, stop: Arc<AtomicBool>, deadline: Option<Instant>) -> Self {
        Self { tcp, stop, stop_io: true, deadline, yield_idle: false }
    }

    fn waited(&self, write_until: Option<Instant>) -> Option<io::Error> {
        if self.stop_io && self.stop.load(Ordering::Acquire) {
            return Some(closing());
        }
        let until = self.deadline.into_iter().chain(write_until).min();
        if until.is_some_and(|d| Instant::now() >= d) {
            return Some(io::Error::new(io::ErrorKind::TimedOut, "it took longer than its timeout"));
        }
        None
    }
}

/// How long one write may wait for a peer that does not read, when no deadline is shorter.
const WRITE_GIVE_UP: Duration = Duration::from_secs(30);

impl Read for Sock {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        loop {
            match self.tcp.read(buf) {
                Err(e) if slice_kind(&e) => {
                    if let Some(e) = self.waited(None) {
                        return Err(e);
                    }
                    if self.yield_idle {
                        return Err(io::ErrorKind::WouldBlock.into());
                    }
                }
                r => return r,
            }
        }
    }
}

impl Write for Sock {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        let give_up = Instant::now() + WRITE_GIVE_UP;
        loop {
            match self.tcp.write(buf) {
                Err(e) if slice_kind(&e) => {
                    if let Some(e) = self.waited(Some(give_up)) {
                        return Err(e);
                    }
                }
                r => return r,
            }
        }
    }
    fn flush(&mut self) -> io::Result<()> {
        self.tcp.flush()
    }
}
