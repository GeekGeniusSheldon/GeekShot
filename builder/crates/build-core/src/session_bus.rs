//! Linux: what the game's play needs of the session bus, asked by the builder for it (docs/dev/reference/sandbox.md,
//! "The session bus"): the screen saver held off (`org.freedesktop.ScreenSaver.Inhibit` and
//! `UnInhibit`) and the game registered with GameMode (`com.feralinteractive.GameMode.RegisterGameByPID`,
//! taken back at the end), so the confined game itself has no session bus at all. In a Flatpak or a Snap the screen
//! saver is asked through the desktop portal instead (`org.freedesktop.portal.Inhibit`, idle).
//!
//! A small client of D-Bus's wire protocol for these services: the session bus's `unix:path=` or
//! `unix:abstract=` address (`DBUS_SESSION_BUS_ADDRESS`, else `$XDG_RUNTIME_DIR/bus`), the EXTERNAL sign-in as this
//! user, `Hello`, and method calls whose arguments are strings and 32-bit integers. The builder reads the screen saver
//! reply at game exit. A missing service does not prevent play.

use std::io::{Read, Write};
use std::os::unix::net::UnixStream;
use std::time::{Duration, Instant};

const SCREEN_SAVER: &str = "org.freedesktop.ScreenSaver";
const SCREEN_SAVER_PATH: &str = "/org/freedesktop/ScreenSaver";

/// The session bus's socket: its path or abstract name, and whether it is abstract.
#[must_use]
pub fn address(addr: Option<&str>, runtime_dir: Option<&str>) -> Option<(Vec<u8>, bool)> {
    let Some(addr) = addr.filter(|a| !a.is_empty()) else {
        return runtime_dir.filter(|d| d.starts_with('/')).map(|d| (format!("{d}/bus").into_bytes(), false));
    };
    for one in addr.split(';') {
        let Some(kvs) = one.strip_prefix("unix:") else { continue };
        for kv in kvs.split(',') {
            let (raw, abstract_) = if let Some(v) = kv.strip_prefix("path=") {
                (v, false)
            } else if let Some(v) = kv.strip_prefix("abstract=") {
                (v, true)
            } else {
                continue;
            };
            let Some(v) = unescape(raw) else { continue };
            if !v.is_empty() && !v.contains(&0) && (abstract_ || v[0] == b'/') {
                return Some((v, abstract_));
            }
        }
    }
    None
}

/// An address value's `%xx` escapes undone (`None` for a broken one).
fn unescape(s: &str) -> Option<Vec<u8>> {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' {
            let hex = std::str::from_utf8(b.get(i + 1..i + 3)?).ok()?;
            out.push(u8::from_str_radix(hex, 16).ok()?);
            i += 3;
        } else {
            out.push(b[i]);
            i += 1;
        }
    }
    Some(out)
}

/// A method call's argument.
#[derive(Clone, Copy, Debug)]
pub enum Arg<'a> {
    /// `s`.
    Str(&'a str),
    /// `i`.
    I32(i32),
    /// `u`.
    U32(u32),
    /// `a{sv}`, empty.
    NoOptions,
}

fn pad(out: &mut Vec<u8>, to: usize) {
    while !out.len().is_multiple_of(to) {
        out.push(0);
    }
}

fn put_str(out: &mut Vec<u8>, s: &str) {
    pad(out, 4);
    out.extend_from_slice(&u32::try_from(s.len()).unwrap_or(0).to_le_bytes());
    out.extend_from_slice(s.as_bytes());
    out.push(0);
}

/// A method call's message (little-endian, serial `serial`): to `dest` at `path`, `iface.member(args)`.
#[must_use]
pub fn method_call(serial: u32, dest: &str, path: &str, iface: &str, member: &str, args: &[Arg<'_>]) -> Vec<u8> {
    let mut body = Vec::new();
    let mut sig = String::new();
    for a in args {
        match a {
            Arg::Str(s) => {
                sig.push('s');
                put_str(&mut body, s);
            }
            Arg::I32(v) => {
                sig.push('i');
                pad(&mut body, 4);
                body.extend_from_slice(&v.to_le_bytes());
            }
            Arg::U32(v) => {
                sig.push('u');
                pad(&mut body, 4);
                body.extend_from_slice(&v.to_le_bytes());
            }
            Arg::NoOptions => {
                // (an array's length, then its first element's alignment, 8 for a dict entry, even when empty)
                sig.push_str("a{sv}");
                pad(&mut body, 4);
                body.extend_from_slice(&0u32.to_le_bytes());
                pad(&mut body, 8);
            }
        }
    }
    // (header fields, a(yv): each 8-aligned, its code, its signature, its value)
    let mut fields = Vec::new();
    let mut field = |code: u8, ty: u8, f: &mut dyn FnMut(&mut Vec<u8>)| {
        pad(&mut fields, 8);
        fields.extend_from_slice(&[code, 1, ty, 0]);
        f(&mut fields);
    };
    field(1, b'o', &mut |o| put_str(o, path));
    field(2, b's', &mut |o| put_str(o, iface));
    field(3, b's', &mut |o| put_str(o, member));
    field(6, b's', &mut |o| put_str(o, dest));
    if !sig.is_empty() {
        field(8, b'g', &mut |o| {
            o.push(u8::try_from(sig.len()).unwrap_or(0));
            o.extend_from_slice(sig.as_bytes());
            o.push(0);
        });
    }
    let mut m = vec![b'l', 1, 0, 1];
    m.extend_from_slice(&u32::try_from(body.len()).unwrap_or(0).to_le_bytes());
    m.extend_from_slice(&serial.to_le_bytes());
    m.extend_from_slice(&u32::try_from(fields.len()).unwrap_or(0).to_le_bytes());
    m.extend_from_slice(&fields);
    pad(&mut m, 8);
    m.extend_from_slice(&body);
    m
}

/// A connection to the session bus, signed in and greeted. Dropped: closed (what it holds is let go by the bus).
pub struct Bus {
    sock: UnixStream,
    serial: u32,
}

impl Bus {
    /// The session bus of this user's session, `None` when there is none or it does not take us.
    #[must_use]
    #[allow(unsafe_code)]
    pub fn session() -> Option<Bus> {
        let addr = std::env::var("DBUS_SESSION_BUS_ADDRESS").ok();
        let run = std::env::var("XDG_RUNTIME_DIR").ok();
        let (name, abstract_) = address(addr.as_deref(), run.as_deref())?;
        let sock = if abstract_ {
            use std::os::linux::net::SocketAddrExt;
            let a = std::os::unix::net::SocketAddr::from_abstract_name(&name).ok()?;
            UnixStream::connect_addr(&a).ok()?
        } else {
            use std::os::unix::ffi::OsStrExt;
            UnixStream::connect(std::ffi::OsStr::from_bytes(&name)).ok()?
        };
        sock.set_read_timeout(Some(std::time::Duration::from_secs(2))).ok()?;
        sock.set_write_timeout(Some(std::time::Duration::from_secs(2))).ok()?;
        let mut bus = Bus { sock, serial: 0 };
        // SAFETY: a plain call.
        let uid = unsafe { libc::getuid() }.to_string();
        let hex: String = uid.bytes().map(|b| format!("{b:02x}")).collect();
        bus.sock.write_all(format!("\0AUTH EXTERNAL {hex}\r\n").as_bytes()).ok()?;
        let mut line = Vec::new();
        let mut c = [0u8; 1];
        while line.len() < 512 && !line.ends_with(b"\r\n") {
            bus.sock.read_exact(&mut c).ok()?;
            line.push(c[0]);
        }
        if !line.starts_with(b"OK ") {
            return None;
        }
        bus.sock.write_all(b"BEGIN\r\n").ok()?;
        bus.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello", &[])?;
        Some(bus)
    }

    /// A method call sent (its answer not waited for): `None` when the bus is gone.
    pub fn call(&mut self, dest: &str, path: &str, iface: &str, member: &str, args: &[Arg<'_>]) -> Option<()> {
        self.serial += 1;
        self.sock.write_all(&method_call(self.serial, dest, path, iface, member, args)).ok()
    }

    // Read through Hello, NameAcquired and any GameMode reply. One deadline covers all messages and
    // partial reads so a missing or stalled screen saver cannot hold up shutdown indefinitely.
    fn screen_saver_cookie(&mut self, serial: u32) -> Option<(String, u32)> {
        let deadline = Instant::now() + Duration::from_secs(1);
        let mut read = |mut bytes: &mut [u8]| -> Option<()> {
            while !bytes.is_empty() {
                self.sock.set_read_timeout(Some(deadline.checked_duration_since(Instant::now())?)).ok()?;
                let n = self.sock.read(bytes).ok()?;
                if n == 0 {
                    return None;
                }
                bytes = &mut bytes[n..];
            }
            Some(())
        };
        // The expected replies are small. Never allocate based on a length supplied by the bus.
        let mut data = [0; 8192];
        loop {
            let mut header = [0; 16];
            read(&mut header)?;
            if header[3] != 1 {
                return None;
            }
            let word = match header[0] {
                b'l' => u32::from_le_bytes,
                b'B' => u32::from_be_bytes,
                _ => return None,
            };
            let body = word(header[4..8].try_into().ok()?) as usize;
            let fields = word(header[12..16].try_into().ok()?) as usize;
            let padded = fields.checked_next_multiple_of(8)?;
            let mut remaining = padded.checked_add(body)?;
            // D-Bus limits the whole message, including this fixed header, to 128 MiB.
            if remaining > 128 * 1024 * 1024 - header.len() {
                return None;
            }
            if matches!(header[1], 2 | 3) && padded <= data.len() {
                read(&mut data[..padded])?;
                remaining = body;
                let reply = reply_fields(&data[..fields], word)?;
                if reply.serial == serial {
                    if header[1] != 2 || !reply.unsigned || body != 4 {
                        return None;
                    }
                    let sender = reply.sender.filter(|s| s.starts_with(':'))?;
                    let mut cookie = [0; 4];
                    read(&mut cookie)?;
                    return Some((sender.to_owned(), word(cookie)));
                }
            }
            // An unrelated reply (such as a GameMode error) can be larger than our buffer.
            // Consume exactly this message under the same deadline, then look for the cookie.
            while remaining != 0 {
                let n = remaining.min(data.len());
                read(&mut data[..n])?;
                remaining -= n;
            }
        }
    }
}

#[derive(Default)]
struct Reply<'a> {
    serial: u32,
    sender: Option<&'a str>,
    unsigned: bool,
}

// D-Bus header fields are 8-aligned (code, variant). Skip the standard fields we don't need,
// including the destination and error name. Only a single unsigned integer is a cookie.
fn reply_fields(fields: &[u8], word: fn([u8; 4]) -> u32) -> Option<Reply<'_>> {
    let mut reply = Reply::default();
    let mut rest = fields;
    while !rest.is_empty() {
        let (&[code, 1, ty, 0], tail) = rest.split_first_chunk::<4>()? else { return None };
        rest = tail;
        match ty {
            b'u' => {
                let (value, tail) = rest.split_first_chunk()?;
                if code == 5 {
                    reply.serial = word(*value);
                }
                rest = tail;
            }
            b's' | b'o' | b'g' => {
                let len = if ty == b'g' {
                    let (&len, tail) = rest.split_first()?;
                    rest = tail;
                    usize::from(len)
                } else {
                    let (len, tail) = rest.split_first_chunk()?;
                    rest = tail;
                    word(*len) as usize
                };
                let (value, tail) = rest.split_at_checked(len)?;
                rest = tail.strip_prefix(&[0])?;
                match (code, ty) {
                    (7, b's') => reply.sender = Some(std::str::from_utf8(value).ok()?),
                    (8, b'g') => reply.unsigned = value == b"u",
                    _ => {}
                }
            }
            _ => return None,
        }
        let next = (fields.len() - rest.len()).next_multiple_of(8);
        rest = fields.get(next..).unwrap_or_default();
    }
    Some(reply)
}

/// What the builder holds for a game it plays: the screen saver held off, and the game registered with GameMode,
/// both let go when dropped (the game ended).
pub struct Playing {
    bus: Bus,
    game: i32,
    inhibit_serial: Option<u32>,
}

impl Playing {
    /// For the game `pid`: `None` without a session bus.
    #[must_use]
    pub fn start(pid: u32) -> Option<Playing> {
        Self::start_on(Bus::session()?, pid, sandboxed_app())
    }

    fn start_on(mut bus: Bus, pid: u32, portal: bool) -> Option<Playing> {
        let game = i32::try_from(pid).ok()?;
        let me = i32::try_from(std::process::id()).ok()?;
        let inhibit_serial = if portal {
            // (a Flatpak or a Snap: the screen saver is asked through the desktop portal, idle only (8); it lasts while
            // this connection is open)
            bus.call(
                "org.freedesktop.portal.Desktop",
                "/org/freedesktop/portal/desktop",
                "org.freedesktop.portal.Inhibit",
                "Inhibit",
                &[Arg::Str(""), Arg::U32(8), Arg::NoOptions],
            );
            None
        } else {
            bus.call(
                SCREEN_SAVER,
                SCREEN_SAVER_PATH,
                SCREEN_SAVER,
                "Inhibit",
                &[Arg::Str("Longshot"), Arg::Str("Playing")],
            )
            .map(|()| bus.serial)
        };
        bus.call(
            "com.feralinteractive.GameMode",
            "/com/feralinteractive/GameMode",
            "com.feralinteractive.GameMode",
            "RegisterGameByPID",
            &[Arg::I32(me), Arg::I32(game)],
        );
        Some(Playing { bus, game, inhibit_serial })
    }
}

/// Whether the builder runs in a Flatpak (`/.flatpak-info`) or a Snap (`$SNAP`), where the screen saver is the portal's.
fn sandboxed_app() -> bool {
    std::path::Path::new("/.flatpak-info").exists() || std::env::var_os("SNAP").is_some()
}

impl Drop for Playing {
    fn drop(&mut self) {
        let me = i32::try_from(std::process::id()).unwrap_or(0);
        self.bus.call(
            "com.feralinteractive.GameMode",
            "/com/feralinteractive/GameMode",
            "com.feralinteractive.GameMode",
            "UnregisterGameByPID",
            &[Arg::I32(me), Arg::I32(self.game)],
        );
        // On a quick exit KDE can miss the disconnect before it starts watching the sender.
        // Return the cookie to the service that issued it, even if its well-known name changed hands.
        if let Some(serial) = self.inhibit_serial
            && let Some((sender, cookie)) = self.bus.screen_saver_cookie(serial)
        {
            self.bus.call(&sender, SCREEN_SAVER_PATH, SCREEN_SAVER, "UnInhibit", &[Arg::U32(cookie)]);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    // The bus prefixes a return with the call's serial, the service's unique name and the body signature.
    fn reply(to: u32, signature: u8, value: u32) -> Vec<u8> {
        response(to, signature, &value.to_le_bytes(), None)
    }

    fn response(to: u32, signature: u8, body: &[u8], error: Option<&str>) -> Vec<u8> {
        let mut m = vec![b'l', if error.is_some() { 3 } else { 2 }, 0, 1];
        m.extend(u32::try_from(body.len()).unwrap().to_le_bytes());
        m.extend(42u32.to_le_bytes());
        m.extend(0u32.to_le_bytes());
        m.extend([5, 1, b'u', 0]);
        m.extend(to.to_le_bytes());
        m.extend([7, 1, b's', 0]);
        put_str(&mut m, ":1.25");
        if let Some(name) = error {
            pad(&mut m, 8);
            m.extend([4, 1, b's', 0]);
            put_str(&mut m, name);
        }
        pad(&mut m, 8);
        m.extend([8, 1, b'g', 0, 1, signature, 0]);
        let fields = u32::try_from(m.len() - 16).unwrap();
        m[12..16].copy_from_slice(&fields.to_le_bytes());
        pad(&mut m, 8);
        m.extend(body);
        m
    }

    fn play_and_exit(portal: bool, replies: &[u8]) -> Vec<u8> {
        let (sock, mut desktop) = UnixStream::pair().unwrap();
        desktop.write_all(replies).unwrap();
        desktop.shutdown(std::net::Shutdown::Write).unwrap();
        let playing = Playing::start_on(Bus { sock, serial: 1 }, 42, portal).unwrap();
        drop(playing);

        let mut sent = Vec::new();
        // Closing with unread replies resets a Unix socket. Check the calls already sent in that case too.
        if let Err(e) = desktop.read_to_end(&mut sent) {
            assert_eq!(e.kind(), std::io::ErrorKind::ConnectionReset);
        }
        sent
    }

    #[test]
    fn even_an_immediate_exit_releases_only_the_screen_savers_cookie() {
        // Hello was call 1. GameMode can answer before the screen saver.
        let sent = play_and_exit(false, &[reply(3, b'u', 99), reply(2, b'u', 0x12345678)].concat());
        assert_cookie_released(&sent);
    }

    #[test]
    fn a_large_unrelated_error_does_not_hide_the_cookie() {
        let mut diagnostic = Vec::new();
        put_str(&mut diagnostic, &"x".repeat(16 * 1024));
        let error = response(3, b's', &diagnostic, Some("org.freedesktop.DBus.Error.Failed"));
        let sent = play_and_exit(false, &[error, reply(2, b'u', 0x12345678)].concat());
        assert_cookie_released(&sent);
    }

    fn assert_cookie_released(sent: &[u8]) {
        let release = method_call(
            5,
            ":1.25",
            "/org/freedesktop/ScreenSaver",
            "org.freedesktop.ScreenSaver",
            "UnInhibit",
            &[Arg::U32(0x12345678)],
        );
        assert!(sent.ends_with(&release), "the screen saver never got its cookie back");
    }

    #[test]
    fn a_stalled_cookie_does_not_block_shutdown() {
        let (sock, mut desktop) = UnixStream::pair().unwrap();
        let playing = Playing::start_on(Bus { sock, serial: 1 }, 42, false).unwrap();
        let mut partial = reply(2, b'u', 42);
        partial.pop();
        desktop.write_all(&partial).unwrap();

        // Keep the writer open. If cleanup never times out, the peer's read timeout fails the test.
        desktop.set_read_timeout(Some(std::time::Duration::from_secs(4))).unwrap();
        let cleanup = std::thread::spawn(move || drop(playing));
        let mut sent = Vec::new();
        desktop.read_to_end(&mut sent).expect("builder did not close the connection");
        cleanup.join().unwrap();
        assert!(!sent.windows(b"UnInhibit".len()).any(|w| w == b"UnInhibit"));
    }

    #[test]
    fn no_cookie_is_released_for_an_error_a_broken_reply_or_the_portal() {
        let error = response(2, b'u', &42u32.to_le_bytes(), Some("org.freedesktop.DBus.Error.Failed"));
        let signed = reply(2, b'i', 42);
        let mut oversized = reply(2, b'u', 42);
        oversized[4..8].copy_from_slice(&u32::MAX.to_le_bytes());
        for sent in [
            play_and_exit(false, &[]),
            play_and_exit(false, &error),
            play_and_exit(false, &signed),
            play_and_exit(false, &oversized),
            play_and_exit(true, &reply(2, b'u', 42)),
        ] {
            assert!(!sent.windows(b"UnInhibit".len()).any(|w| w == b"UnInhibit"));
            assert!(sent.windows(b"UnregisterGameByPID".len()).any(|w| w == b"UnregisterGameByPID"));
        }
    }

    #[test]
    fn the_address_is_the_sessions_or_the_runtime_folders() {
        assert_eq!(address(Some("unix:path=/run/user/1/bus"), None), Some((b"/run/user/1/bus".to_vec(), false)));
        assert_eq!(
            address(Some("tcp:host=x;unix:abstract=/tmp/dbus-%41b,guid=1"), None),
            Some((b"/tmp/dbus-Ab".to_vec(), true))
        );
        assert_eq!(address(Some("unix:path=relative"), None), None);
        assert_eq!(address(None, Some("/run/user/7")), Some((b"/run/user/7/bus".to_vec(), false)));
        assert_eq!(address(Some("unix:path=/x%zz"), None), None);
    }

    #[test]
    fn a_method_call_is_the_wire_format() {
        let m = method_call(3, "a.b", "/a", "a.b", "M", &[Arg::Str("x"), Arg::I32(-1)]);
        assert_eq!(&m[..4], &[b'l', 1, 0, 1]);
        let body = u32::from_le_bytes(m[4..8].try_into().unwrap()) as usize;
        let fields = u32::from_le_bytes(m[12..16].try_into().unwrap()) as usize;
        assert_eq!(u32::from_le_bytes(m[8..12].try_into().unwrap()), 3);
        let start = (16 + fields).div_ceil(8) * 8;
        assert_eq!(m.len(), start + body);
        // (body: "x" as u32 1, 'x', 0, padded to 4, then -1)
        assert_eq!(&m[start..], &[1, 0, 0, 0, b'x', 0, 0, 0, 0xff, 0xff, 0xff, 0xff]);
        assert!(m[16..16 + fields].windows(4).any(|w| w == [8, 1, b'g', 0]), "a signature field");
        // (the portal's: "" then u 8 then an empty a{sv}, its length padded to 8)
        let m = method_call(1, "a.b", "/a", "a.b", "M", &[Arg::Str(""), Arg::U32(8), Arg::NoOptions]);
        let body = u32::from_le_bytes(m[4..8].try_into().unwrap()) as usize;
        assert_eq!(&m[m.len() - body..], &[0, 0, 0, 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0]);
    }
}
