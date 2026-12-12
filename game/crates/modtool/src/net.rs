//! The one module that touches the network and git: an HTTPS download of a URL, a git remote's refs, and a shallow
//! git fetch of one commit. Everything else asks a [`Net`], so the tests run on [`FakeNet`] with no network at all.
//!
//! The real one ([`SystemNet`]) runs the system's programs, as the builder's other downloads do: curl with the
//! builder's own options (`build_core::curl`: no .curlrc, HTTPS alone and on every redirect, a stalled download given
//! up), and the `git` command. No HTTP client or git library of our own: curl and git carry the system's
//! certificates, proxies and SSH keys, and git's own library (gix) would be most of the builder's size again.
//!
//! What a URL may be: HTTPS for a download (never plain http, never a file); for git, `https://`, `ssh://` or
//! `user@host:path`, and only those (git's other transports, `ext::` and `file://` among them, are refused by
//! [`git_url_ok`] and again by git's own `protocol.allow`). No URL may start with `-`, so none is read as an option.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::rc::Rc;
use std::sync::Mutex;
use std::time::Duration;

use crate::cx::BuilderCx;
use crate::download::Downloaded;

/// Why a fetch failed.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum NetError {
    /// A URL this module does not fetch (plain http, a file, an option).
    #[error("{0}: not an https:// URL (or a git URL: https://, ssh://, user@host:path)")]
    Refused(String),
    /// More bytes than the caller takes.
    #[error("{0}: larger than {1} bytes")]
    TooBig(String, u64),
    /// More bytes than the disk it is written to has room for: the URL, the bytes, the room.
    #[error("{0}: {1} bytes to download, {2} free on the cache's disk")]
    NoSpace(String, u64, u64),
    /// The caller cancelled it.
    #[error("cancelled")]
    Cancelled,
    /// The download or git failed: why.
    #[error("{0}")]
    Failed(String),
}

/// A git remote's refs: its default branch's newest commit, the branch's name and its tags.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Remote {
    /// The default branch's (`HEAD`'s) newest commit.
    pub head: String,
    /// The default branch's name, when the remote says it.
    pub branch: Option<String>,
    /// Each tag and the commit it names (an annotated tag's commit, not the tag object), in the remote's order.
    pub tags: Vec<(String, String)>,
}

/// What a fetch may stop for: the caller's cancel flag, and where its progress goes (`done`, `total` bytes, `total`
/// 0 when not known).
pub struct Watch<'a> {
    /// Whether the caller cancelled.
    pub cancelled: &'a dyn Fn() -> bool,
    /// Bytes so far.
    pub progress: &'a dyn Fn(u64, u64),
}

impl Watch<'_> {
    /// A watch that never cancels and reports nothing.
    pub fn none() -> Watch<'static> {
        Watch { cancelled: &|| false, progress: &|_, _| {} }
    }
}

/// The network, as the sources and installs use it.
pub trait Net {
    /// `url`'s bytes (HTTPS), refused past `cap` bytes: a small file (a repo's index, its signature, an image). A
    /// mod's package goes through [`Net::download`].
    fn get(&self, url: &str, cap: u64, watch: &Watch<'_>) -> Result<Vec<u8>, NetError>;
    /// `url`'s bytes (HTTPS) written to a new file in `dir` as they arrive, never held in memory
    /// ([`crate::download::to_file`]): refused past `cap` bytes (by the size the server says, before anything is
    /// written, and where the body runs past it) or past the room on `dir`'s disk; the file removed on any error.
    fn download(&self, url: &str, cap: u64, dir: &Path, watch: &Watch<'_>) -> Result<Downloaded, NetError>;
    /// The git remote's refs.
    fn git_remote(&self, url: &str) -> Result<Remote, NetError>;
    /// The commit `rev` names (a full commit id, a tag's or a branch's name) fetched shallow from the git remote
    /// `url` and checked out into `into` (a new or empty folder; its `.git` is left there, a dot folder no mod ships).
    /// The commit's full id.
    fn git_fetch(&self, url: &str, rev: &str, into: &Path, watch: &Watch<'_>) -> Result<String, NetError>;
}

#[cfg(test)]
thread_local! {
    /// The tests' network, in place of the system's.
    static TEST: std::cell::RefCell<Option<Rc<dyn Net>>> = const { std::cell::RefCell::new(None) };
}

/// The system's network for the builder's context: curl and git, downloads written under `<cache>/mods/tmp` (a
/// test's [`FakeNet`] when it set one).
#[must_use]
pub fn system(cx: &BuilderCx<'_>) -> Rc<dyn Net> {
    #[cfg(test)]
    if let Some(n) = TEST.with(|t| t.borrow().clone()) {
        return n;
    }
    Rc::new(SystemNet { scratch: cx.cache_dir.join("mods").join("tmp") })
}

/// Runs `f` with `net` as the system's network (on this thread).
#[cfg(test)]
pub(crate) fn with_test<T>(net: Rc<dyn Net>, f: impl FnOnce() -> T) -> T {
    TEST.with(|t| *t.borrow_mut() = Some(net));
    let out = f();
    TEST.with(|t| *t.borrow_mut() = None);
    out
}

/// Whether `url` is one a download takes: `https://` and a host, no spaces or control characters.
#[must_use]
pub fn https_ok(url: &str) -> bool {
    url.strip_prefix("https://").is_some_and(|rest| {
        !rest.is_empty() && !rest.starts_with('/') && url.chars().all(|c| !c.is_whitespace() && !c.is_control())
    })
}

/// Whether `url` is a git URL this module fetches: `https://`, `ssh://`, or scp's `user@host:path`.
#[must_use]
pub fn git_url_ok(url: &str) -> bool {
    if url.starts_with('-') || url.chars().any(|c| c.is_whitespace() || c.is_control()) {
        return false;
    }
    if https_ok(url) {
        return true;
    }
    if let Some(rest) = url.strip_prefix("ssh://") {
        return !rest.is_empty() && !rest.starts_with('/');
    }
    // (scp's form: user@host:path, no "://")
    !url.contains("://")
        && url.split_once(':').is_some_and(|(host, path)| {
            host.split_once('@').is_some_and(|(u, h)| !u.is_empty() && !h.is_empty() && !h.contains('/'))
                && !path.is_empty()
        })
}

/// Whether `rev` is a ref or commit git may be asked for: letters, digits and `._/-`, not starting with `-`.
fn rev_ok(rev: &str) -> bool {
    !rev.is_empty()
        && !rev.starts_with('-')
        && !rev.contains("..")
        && rev.bytes().all(|c| c.is_ascii_alphanumeric() || b"._/-".contains(&c))
}

/// The real network: the system's curl and git.
#[derive(Debug, Clone)]
pub struct SystemNet {
    /// Where downloads are written while they run (a folder of the builder's cache).
    pub scratch: PathBuf,
}

/// How often a running download is looked at (its size, the cancel flag).
const POLL: Duration = Duration::from_millis(100);

impl SystemNet {
    /// curl writes the body to its standard output, read here a chunk at a time into the file
    /// ([`crate::download::to_file`]), and the responses' headers to a file of their own (`-D`, flushed as they come,
    /// before the body): the last one's `Content-Length` is the size checked against the disk's room before the first
    /// byte is written (curl's `--max-filesize` refuses one past `cap` itself). One try: curl's exit code beside an
    /// error, when curl ran.
    fn download_once(
        url: &str,
        cap: u64,
        dir: &Path,
        watch: &Watch<'_>,
    ) -> Result<Downloaded, (NetError, Option<Duration>)> {
        let failed = |why: String| (NetError::Failed(why), None);
        std::fs::create_dir_all(dir).map_err(|e| failed(format!("{}: {e}", dir.display())))?;
        let heads = build_core::fsx::temporary(&dir.join("headers"));
        let mut cmd = build_core::child::command(Self::curl().map_err(|e| (e, None))?);
        cmd.args(download_args(url, cap, &heads)).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
        let mut child = build_core::child::spawn(&mut cmd).map_err(|e| failed(format!("curl did not start: {e}")))?;
        let stdout = child.stdout.take().expect("piped");
        // (the body read on a thread of its own, a few chunks ahead at most: this one watches the cancel flag)
        let (tx, rx) = std::sync::mpsc::sync_channel::<std::io::Result<Vec<u8>>>(4);
        let reader = std::thread::spawn(move || {
            let mut stdout = stdout;
            loop {
                let mut buf = vec![0u8; 1 << 16];
                let sent = match std::io::Read::read(&mut stdout, &mut buf) {
                    Ok(0) => return,
                    Ok(n) => {
                        buf.truncate(n);
                        tx.send(Ok(buf))
                    }
                    Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                    Err(e) => tx.send(Err(e)),
                };
                if sent.is_err() {
                    return;
                }
            }
        });
        let mut body = Piped { rx, pending: Vec::new(), at: 0, cancelled: watch.cancelled };
        // (the first chunk waited for: the headers are in their file by then)
        let started = body.fill();
        let declared = crate::download::declared_length_in(&heads);
        let got =
            started
                .map_err(|e| {
                    if (watch.cancelled)() { NetError::Cancelled } else { NetError::Failed(format!("{url}: {e}")) }
                })
                .and_then(|()| crate::download::to_file(&mut body, declared, cap, dir, url, watch));
        drop(body);
        if got.is_err() {
            let _ = child.kill();
        }
        let status = child.wait();
        let _ = reader.join();
        let head_text = std::fs::read(&heads).map(|h| String::from_utf8_lossy(&h).into_owned()).unwrap_or_default();
        let _ = std::fs::remove_file(&heads);
        let status = status.map_err(|e| failed(format!("curl: {e}")))?;
        // (curl's 63: past --max-filesize, by the size the server said or by the body)
        if status.code() == Some(63) {
            return Err((NetError::TooBig(url.into(), cap), None));
        }
        if !status.success() {
            let mut err = String::new();
            if let Some(mut e) = child.stderr.take() {
                let _ = std::io::Read::read_to_string(&mut e, &mut err);
            }
            // (`got` dropped: its file removed; a cancel or the disk's room said as such, not as curl's failure)
            return Err(match got {
                Err(e @ (NetError::Cancelled | NetError::NoSpace(..) | NetError::TooBig(..))) => (e, None),
                _ => (
                    NetError::Failed(format!("{url}: the download failed ({status}): {}", err.trim())),
                    status.code().and_then(|c| retry_wait(c, &head_text)),
                ),
            });
        }
        got.map_err(|e| (e, None))
    }

    fn curl() -> Result<PathBuf, NetError> {
        build_core::curl::downloader("curl", std::env::var_os("PATH"), &[])
            .ok_or_else(|| NetError::Failed("there is no curl on this PC (Windows 10 and 11 have one)".into()))
    }

    /// git with what every call of ours sets: no prompt for a password, no hooks, no links checked out, and only the
    /// transports [`git_url_ok`] takes.
    fn git() -> Command {
        let mut c = build_core::child::command("git");
        let hooks = if cfg!(windows) { "NUL" } else { "/dev/null" };
        c.args(["-c", "protocol.allow=never", "-c", "protocol.https.allow=always", "-c", "protocol.ssh.allow=always"])
            .args([
                "-c",
                &format!("core.hooksPath={hooks}"),
                "-c",
                "core.symlinks=false",
                "-c",
                "core.protectNTFS=true",
                // (the commit's bytes as committed, whatever the player's git does with line ends: the content hash a
                // repo publishes is over them)
                "-c",
                "core.autocrlf=false",
                "-c",
                "core.eol=lf",
            ])
            .args(["-c", "advice.detachedHead=false", "-c", "init.defaultBranch=main"])
            .env("GIT_TERMINAL_PROMPT", "0")
            .env("GIT_CONFIG_NOSYSTEM", "1")
            .stdin(Stdio::null());
        c
    }

    /// The checkout of a fetched commit into `into`, as committed: [`Self::git`] without the player's own git config
    /// either (a global filter, such as Git LFS's, or line-end setting would change the files, and their content hash
    /// with them). Only here: fetching keeps the player's config (a proxy, a certificate authority).
    /// The repository's own `.gitattributes` turned off for the checkout into `into` (a fresh `git init`): its
    /// `$GIT_DIR/info/attributes`, which git reads before (and over) any in the tree, unsets every attribute that changes
    /// a file's bytes on the way out (line ends, filters such as Git LFS's, `$Id$` expansion, re-encoding), so the files
    /// are the committed blobs, whatever the repository asks for.
    fn committed_bytes_only(into: &Path) -> std::io::Result<()> {
        let info = into.join(".git").join("info");
        std::fs::create_dir_all(&info)?;
        std::fs::write(info.join("attributes"), "* -text -eol -crlf -filter -ident -working-tree-encoding\n")
    }

    fn checkout_command(into: &Path) -> Command {
        let mut c = Self::git();
        c.arg("-C")
            .arg(into)
            .args(["checkout", "-q", "--detach", "FETCH_HEAD"])
            .env("GIT_CONFIG_GLOBAL", if cfg!(windows) { "NUL" } else { "/dev/null" });
        c
    }

    fn run_git(c: &mut Command, what: &str) -> Result<Vec<u8>, NetError> {
        let out = build_core::child::output(c).map_err(|e| {
            NetError::Failed(if e.kind() == std::io::ErrorKind::NotFound {
                concat!(
                    "git is not installed on this PC (a git source needs it, and a mod released as a commit on a host ",
                    "whose archive of it Longshot can't use: https://git-scm.com)"
                )
                .into()
            } else {
                format!("git did not start: {e}")
            })
        })?;
        if out.status.success() {
            Ok(out.stdout)
        } else {
            let err = String::from_utf8_lossy(&out.stderr);
            Err(NetError::Failed(format!("{what}: git failed ({}): {}", out.status, err.trim())))
        }
    }
}

impl Net for SystemNet {
    fn get(&self, url: &str, cap: u64, watch: &Watch<'_>) -> Result<Vec<u8>, NetError> {
        if !https_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        std::fs::create_dir_all(&self.scratch)
            .map_err(|e| NetError::Failed(format!("{}: {e}", self.scratch.display())))?;
        let part = build_core::fsx::temporary(&self.scratch.join("download"));
        let mut cmd = build_core::child::command(Self::curl()?);
        cmd.args(build_core::curl::CURL)
            .args(build_core::curl::proxy_args(url))
            .args(["-A", "longshot-mod", "--max-filesize", &cap.to_string(), "-o"])
            .arg(&part)
            .arg("--")
            .arg(url)
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::piped());
        let mut child =
            build_core::child::spawn(&mut cmd).map_err(|e| NetError::Failed(format!("curl did not start: {e}")))?;
        let gone = |r: Result<Vec<u8>, NetError>| {
            let _ = std::fs::remove_file(&part);
            r
        };
        let status = loop {
            if (watch.cancelled)() {
                let _ = child.kill();
                let _ = child.wait();
                return gone(Err(NetError::Cancelled));
            }
            let size = std::fs::metadata(&part).map(|m| m.len()).unwrap_or(0);
            if size > cap {
                let _ = child.kill();
                let _ = child.wait();
                return gone(Err(NetError::TooBig(url.into(), cap)));
            }
            (watch.progress)(size, 0);
            match child.try_wait() {
                Ok(Some(s)) => break s,
                Ok(None) => std::thread::sleep(POLL),
                Err(e) => return gone(Err(NetError::Failed(format!("curl: {e}")))),
            }
        };
        if !status.success() {
            let mut err = String::new();
            if let Some(mut e) = child.stderr.take() {
                let _ = std::io::Read::read_to_string(&mut e, &mut err);
            }
            // (curl's 63: past --max-filesize)
            if status.code() == Some(63) {
                return gone(Err(NetError::TooBig(url.into(), cap)));
            }
            return gone(Err(NetError::Failed(format!("{url}: the download failed ({status}): {}", err.trim()))));
        }
        let bytes = std::fs::read(&part).map_err(|e| NetError::Failed(format!("{}: {e}", part.display())));
        let bytes = gone(bytes)?;
        if bytes.len() as u64 > cap {
            return Err(NetError::TooBig(url.into(), cap));
        }
        Ok(bytes)
    }

    /// One curl at a time (each try a new file, its own hash and headers: curl's own `--retry` can't rewind what it
    /// wrote to its standard output, and would join a failed try's bytes to the next one's), tried again a few times
    /// after a failure that may pass ([`try_again`]: no answer, a timeout, a connection cut), waiting a little longer
    /// each time.
    fn download(&self, url: &str, cap: u64, dir: &Path, watch: &Watch<'_>) -> Result<Downloaded, NetError> {
        if !https_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        let mut wait = Duration::from_secs(1);
        let mut tries = 0;
        loop {
            match Self::download_once(url, cap, dir, watch) {
                Err((NetError::Failed(_), Some(least))) if tries < TRIES_MAX => {
                    tries += 1;
                    let until = std::time::Instant::now() + wait.max(least);
                    while std::time::Instant::now() < until {
                        if (watch.cancelled)() {
                            return Err(NetError::Cancelled);
                        }
                        std::thread::sleep(POLL);
                    }
                    wait *= 2;
                }
                Err((e, _)) => return Err(e),
                Ok(got) => return Ok(got),
            }
        }
    }

    fn git_remote(&self, url: &str) -> Result<Remote, NetError> {
        if !git_url_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        let out = Self::run_git(Self::git().args(["ls-remote", "--symref", "--", url, "HEAD", "refs/tags/*"]), url)?;
        parse_ls_remote(&String::from_utf8_lossy(&out))
            .ok_or_else(|| NetError::Failed(format!("{url}: git says it has no default branch")))
    }

    fn git_fetch(&self, url: &str, rev: &str, into: &Path, watch: &Watch<'_>) -> Result<String, NetError> {
        if !git_url_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        if !rev_ok(rev) {
            return Err(NetError::Failed(format!("{rev}: not a commit or a ref")));
        }
        if (watch.cancelled)() {
            return Err(NetError::Cancelled);
        }
        std::fs::create_dir_all(into).map_err(|e| NetError::Failed(format!("{}: {e}", into.display())))?;
        Self::run_git(Self::git().arg("init").arg("-q").arg(into), url)?;
        Self::run_git(
            Self::git().arg("-C").arg(into).args([
                "fetch",
                "-q",
                "--depth=1",
                "--no-tags",
                "--no-recurse-submodules",
                "--",
                url,
                rev,
            ]),
            url,
        )?;
        if (watch.cancelled)() {
            return Err(NetError::Cancelled);
        }
        Self::committed_bytes_only(into).map_err(|e| NetError::Failed(format!("{}: {e}", into.display())))?;
        Self::run_git(&mut Self::checkout_command(into), url)?;
        let head = Self::run_git(Self::git().arg("-C").arg(into).args(["rev-parse", "HEAD"]), url)?;
        Ok(String::from_utf8_lossy(&head).trim().to_owned())
    }
}

/// How many times a download is tried again after a failure that may pass.
const TRIES_MAX: u32 = 3;

/// Whether curl's exit `code` is a failure that may pass if tried again: the host not found or not answering (6, 7),
/// a transfer cut short or stalled (18, 28, 52, 55, 56), as curl's own `--retry` takes them.
fn try_again(code: i32) -> bool {
    matches!(code, 6 | 7 | 18 | 28 | 52 | 55 | 56)
}

/// The longest a server's `Retry-After` is waited for before a download is tried again.
const RETRY_AFTER_MAX: Duration = Duration::from_secs(60);

/// Whether a try that ended with curl's exit `code` (the responses' `headers` beside it, curl's `-D`) is tried again,
/// and the least wait first: a failure that may pass ([`try_again`]), or an HTTP answer that says so (curl's 22 under
/// `-f`: 408, 429 or a 5xx, the server's `Retry-After` in seconds waited for, at most [`RETRY_AFTER_MAX`]). `None`: it
/// is final (a 404, a 403, a bad certificate...).
fn retry_wait(code: i32, headers: &str) -> Option<Duration> {
    if try_again(code) {
        return Some(Duration::ZERO);
    }
    let status = (code == 22).then(|| crate::download::final_status(headers)).flatten()?;
    if !(status == 408 || status == 429 || (500..=599).contains(&status)) {
        return None;
    }
    Some(crate::download::retry_after(headers).unwrap_or(Duration::ZERO).min(RETRY_AFTER_MAX))
}

/// curl's arguments for one try of a download: the builder's options but `--retry` ([`SystemNet::download`] tries
/// again itself, each time from the start), the body to standard output, the headers to `heads`.
fn download_args(url: &str, cap: u64, heads: &Path) -> Vec<std::ffi::OsString> {
    let mut args: Vec<std::ffi::OsString> = Vec::new();
    let mut skip = false;
    for a in build_core::curl::CURL {
        if std::mem::take(&mut skip) {
            continue;
        }
        if a == "--retry" {
            skip = true;
            continue;
        }
        args.push(a.into());
    }
    args.extend(build_core::curl::proxy_args(url).into_iter().map(Into::into));
    args.extend(["-A", "longshot-mod", "--max-filesize", &cap.to_string(), "-D"].map(Into::into));
    args.push(heads.as_os_str().to_owned());
    args.extend(["-o", "-", "--", url].map(Into::into));
    args
}

/// curl's body as the reading thread passes it on: each read waits [`POLL`] at a time for the next chunk, and gives
/// up when the caller cancels (a stalled download is curl's own to give up).
struct Piped<'a> {
    rx: std::sync::mpsc::Receiver<std::io::Result<Vec<u8>>>,
    pending: Vec<u8>,
    at: usize,
    cancelled: &'a dyn Fn() -> bool,
}

impl Piped<'_> {
    /// The next chunk waited for, unless one is pending (none at the end of the body).
    fn fill(&mut self) -> std::io::Result<()> {
        while self.at >= self.pending.len() {
            if (self.cancelled)() {
                return Err(std::io::Error::other("cancelled"));
            }
            match self.rx.recv_timeout(POLL) {
                Ok(Ok(chunk)) => (self.pending, self.at) = (chunk, 0),
                Ok(Err(e)) => return Err(e),
                Err(std::sync::mpsc::RecvTimeoutError::Timeout) => {}
                Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => return Ok(()),
            }
        }
        Ok(())
    }
}

impl std::io::Read for Piped<'_> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        self.fill()?;
        let n = buf.len().min(self.pending.len() - self.at);
        buf[..n].copy_from_slice(&self.pending[self.at..self.at + n]);
        self.at += n;
        Ok(n)
    }
}

/// `git ls-remote --symref <url> HEAD refs/tags/*`'s answer read: `None` when it names no `HEAD`.
fn parse_ls_remote(text: &str) -> Option<Remote> {
    let mut remote = Remote::default();
    let mut tags: BTreeMap<String, (usize, String)> = BTreeMap::new();
    for line in text.lines() {
        let Some((left, name)) = line.split_once('\t') else { continue };
        if let Some(target) = left.strip_prefix("ref: ") {
            if name == "HEAD" {
                remote.branch = target.strip_prefix("refs/heads/").map(str::to_owned);
            }
        } else if name == "HEAD" {
            remote.head = left.to_owned();
        } else if let Some(tag) = name.strip_prefix("refs/tags/") {
            // (an annotated tag's own line, then its commit's, `^{}`: the commit wins)
            let n = tags.len();
            match tag.strip_suffix("^{}") {
                Some(t) => {
                    let place = tags.get(t).map_or(n, |(i, _)| *i);
                    tags.insert(t.to_owned(), (place, left.to_owned()));
                }
                None => {
                    tags.entry(tag.to_owned()).or_insert((n, left.to_owned()));
                }
            }
        }
    }
    if remote.head.is_empty() {
        return None;
    }
    let mut ordered: Vec<(usize, String, String)> = tags.into_iter().map(|(t, (i, c))| (i, t, c)).collect();
    ordered.sort();
    remote.tags = ordered.into_iter().map(|(_, t, c)| (t, c)).collect();
    Some(remote)
}

/// A git repository the fake network serves: commits (each a tree of files), its default branch's newest, its tags.
#[derive(Debug, Clone, Default)]
pub struct FakeRepo {
    /// The default branch's name.
    pub branch: String,
    /// Each commit's id and its files (path with `/`, bytes).
    pub commits: Vec<(String, BTreeMap<String, Vec<u8>>)>,
    /// The default branch's newest commit.
    pub head: String,
    /// Each tag and its commit.
    pub tags: Vec<(String, String)>,
}

impl FakeRepo {
    /// A commit added with these files (and made the branch's newest); its id.
    pub fn commit(&mut self, files: &[(&str, &[u8])]) -> String {
        let id = format!("{:040x}", self.commits.len() + 1);
        let tree = files.iter().map(|(p, b)| ((*p).to_owned(), b.to_vec())).collect();
        self.commits.push((id.clone(), tree));
        self.head.clone_from(&id);
        id
    }

    /// A tag on the newest commit.
    pub fn tag(&mut self, name: &str) {
        self.tags.push((name.to_owned(), self.head.clone()));
    }
}

/// The tests' network: URLs to bytes and git repositories in memory; it records what was fetched.
#[derive(Debug, Default)]
pub struct FakeNet {
    /// HTTPS URLs and their bytes.
    pub files: Mutex<BTreeMap<String, Vec<u8>>>,
    /// Git URLs and their repositories.
    pub repos: Mutex<BTreeMap<String, FakeRepo>>,
    /// Every URL fetched (downloads, then git as `git <url> <rev>`), in order.
    pub log: Mutex<Vec<String>>,
    /// HTTPS URLs whose bodies are made as they are read: their length and the size the server says.
    pub sized: Mutex<BTreeMap<String, (u64, Option<u64>)>>,
    /// Every [`Net::download`] asked for, in order: its URL and the most bytes it took.
    pub downloads: Mutex<Vec<(String, u64)>>,
}

impl FakeNet {
    /// A body of `len` bytes served at `url` (made as it is read: never in memory), `declared` the size the server
    /// says of it.
    pub fn serve_sized(&self, url: &str, len: u64, declared: Option<u64>) {
        self.sized.lock().expect("lock").insert(url.into(), (len, declared));
    }

    /// A file served at `url`.
    pub fn serve(&self, url: &str, bytes: impl Into<Vec<u8>>) {
        self.files.lock().expect("lock").insert(url.into(), bytes.into());
    }

    /// A git repository served at `url`.
    pub fn serve_git(&self, url: &str, repo: FakeRepo) {
        self.repos.lock().expect("lock").insert(url.into(), repo);
    }

    /// Changes the repository at `url`.
    pub fn edit_git(&self, url: &str, f: impl FnOnce(&mut FakeRepo)) {
        f(self.repos.lock().expect("lock").get_mut(url).expect("a repo served"));
    }

    fn logged(&self, s: String) {
        self.log.lock().expect("lock").push(s);
    }
}

impl Net for FakeNet {
    fn get(&self, url: &str, cap: u64, watch: &Watch<'_>) -> Result<Vec<u8>, NetError> {
        if !https_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        if (watch.cancelled)() {
            return Err(NetError::Cancelled);
        }
        self.logged(url.to_owned());
        let bytes = self.files.lock().expect("lock").get(url).cloned();
        let bytes = bytes.ok_or_else(|| NetError::Failed(format!("{url}: 404")))?;
        if bytes.len() as u64 > cap {
            return Err(NetError::TooBig(url.into(), cap));
        }
        (watch.progress)(bytes.len() as u64, bytes.len() as u64);
        Ok(bytes)
    }

    fn download(&self, url: &str, cap: u64, dir: &Path, watch: &Watch<'_>) -> Result<Downloaded, NetError> {
        if !https_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        if (watch.cancelled)() {
            return Err(NetError::Cancelled);
        }
        self.logged(url.to_owned());
        self.downloads.lock().expect("lock").push((url.to_owned(), cap));
        let sized = self.sized.lock().expect("lock").get(url).copied();
        if let Some((len, declared)) = sized {
            let mut body = std::io::Read::take(std::io::repeat(b'm'), len);
            return crate::download::to_file(&mut body, declared, cap, dir, url, watch);
        }
        let bytes = self.files.lock().expect("lock").get(url).cloned();
        let bytes = bytes.ok_or_else(|| NetError::Failed(format!("{url}: 404")))?;
        crate::download::to_file(&mut bytes.as_slice(), Some(bytes.len() as u64), cap, dir, url, watch)
    }

    fn git_remote(&self, url: &str) -> Result<Remote, NetError> {
        if !git_url_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        let repos = self.repos.lock().expect("lock");
        let r = repos.get(url).ok_or_else(|| NetError::Failed(format!("{url}: no such repository")))?;
        Ok(Remote { head: r.head.clone(), branch: Some(r.branch.clone()), tags: r.tags.clone() })
    }

    fn git_fetch(&self, url: &str, rev: &str, into: &Path, watch: &Watch<'_>) -> Result<String, NetError> {
        if !git_url_ok(url) {
            return Err(NetError::Refused(url.into()));
        }
        if (watch.cancelled)() {
            return Err(NetError::Cancelled);
        }
        self.logged(format!("git {url} {rev}"));
        let repos = self.repos.lock().expect("lock");
        let r = repos.get(url).ok_or_else(|| NetError::Failed(format!("{url}: no such repository")))?;
        let commit = if rev == "HEAD" || rev == r.branch {
            r.head.clone()
        } else if let Some((_, c)) = r.tags.iter().find(|(t, _)| t == rev) {
            c.clone()
        } else {
            rev.to_owned()
        };
        let (_, tree) = r
            .commits
            .iter()
            .find(|(id, _)| *id == commit)
            .ok_or_else(|| NetError::Failed(format!("{url}: no commit {rev}")))?;
        for (path, bytes) in tree {
            let p = into.join(path);
            if let Some(parent) = p.parent() {
                std::fs::create_dir_all(parent).map_err(|e| NetError::Failed(e.to_string()))?;
            }
            std::fs::write(&p, bytes).map_err(|e| NetError::Failed(e.to_string()))?;
        }
        std::fs::create_dir_all(into.join(".git")).map_err(|e| NetError::Failed(e.to_string()))?;
        Ok(commit)
    }
}

#[cfg(test)]
mod tests {

    /// A download's curl never tries again itself: its `--retry` would write a second try's body after the first's
    /// on the same standard output. The other options stay (HTTPS alone), and the tries are the downloader's own.
    #[test]
    fn a_download_s_curl_does_not_retry_and_its_own_tries_are_for_what_may_pass() {
        let args = super::download_args("https://h/x.lsmod", 8 << 30, std::path::Path::new("/c/h"));
        let args: Vec<String> = args.iter().map(|a| a.to_string_lossy().into_owned()).collect();
        assert!(!args.iter().any(|a| a == "--retry"), "{args:?}");
        assert!(args.windows(2).any(|w| w[0] == "--proto" && w[1] == "=https"), "{args:?}");
        assert!(args.windows(2).any(|w| w[0] == "--max-filesize" && w[1] == (8u64 << 30).to_string()), "{args:?}");
        assert_eq!(args.last().map(String::as_str), Some("https://h/x.lsmod"));
        for code in [6, 7, 18, 28, 52, 55, 56] {
            assert!(super::try_again(code), "{code}");
        }
        // (an HTTP error, past --max-filesize, a bad option: never by curl's code alone)
        for code in [22, 63, 2, 60] {
            assert!(!super::try_again(code), "{code}");
        }
    }

    /// F15: an HTTP answer that says to come back (408, 429, a 5xx) is tried again, after the server's `Retry-After`
    /// (at most a minute); a 404 or a 403 is final, as is any answer past a redirect that ended well.
    #[test]
    fn a_busy_or_failing_server_is_tried_again_and_a_missing_file_is_not() {
        use std::time::Duration;
        let h = |status: &str, more: &str| {
            format!("HTTP/1.1 302 Found\r\nLocation: x\r\n\r\nHTTP/2 {status}\r\n{more}\r\n")
        };
        assert_eq!(super::retry_wait(22, &h("429", "retry-after: 5\r\n")), Some(Duration::from_secs(5)));
        assert_eq!(super::retry_wait(22, &h("503", "Retry-After: 3600\r\n")), Some(Duration::from_secs(60)));
        assert_eq!(super::retry_wait(22, &h("502", "")), Some(Duration::ZERO));
        assert_eq!(super::retry_wait(22, &h("408", "")), Some(Duration::ZERO));
        assert_eq!(super::retry_wait(22, &h("404", "")), None);
        assert_eq!(super::retry_wait(22, &h("403", "")), None);
        assert_eq!(super::retry_wait(22, ""), None, "no answer read: final");
        assert_eq!(super::retry_wait(28, ""), Some(Duration::ZERO));
        assert_eq!(super::retry_wait(60, &h("503", "")), None, "a certificate refused: final whatever was said");
    }

    /// A commit's files are checked out as committed, whatever the player's git config says of line ends: with
    /// `core.autocrlf = true` in it (common on Windows) git used to turn LF into CRLF and every git mod's hash failed.
    #[test]
    fn a_checkout_keeps_the_committed_bytes_under_the_players_autocrlf() {
        let tmp = crate::testing::Scratch::new("checkout-autocrlf");
        let run = |dir: &Path, args: &[&str]| {
            let ok = std::process::Command::new("git")
                .arg("-C")
                .arg(dir)
                .args(args)
                .env("GIT_CONFIG_GLOBAL", if cfg!(windows) { "NUL" } else { "/dev/null" })
                .env("GIT_CONFIG_NOSYSTEM", "1")
                .output()
                .map(|o| o.status.success());
            ok.unwrap_or(false)
        };
        let src = tmp.path().join("src");
        std::fs::create_dir_all(&src).unwrap();
        if !run(&src, &["init", "-q"]) {
            return; // (no git here)
        }
        std::fs::write(src.join("mod.toml"), "id = \"a/b\"\nversion = \"1.0.0\"\n").unwrap();
        assert!(run(&src, &["add", "mod.toml"]));
        assert!(run(&src, &["-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "x"]));
        let into = tmp.path().join("into");
        std::fs::create_dir_all(&into).unwrap();
        assert!(run(&into, &["init", "-q"]));
        assert!(run(&into, &["fetch", "-q", "--", src.to_str().unwrap(), "HEAD"]));
        // (the player's own git config, as git finds it in their home)
        let home = tmp.path().join("home");
        std::fs::create_dir_all(&home).unwrap();
        std::fs::write(home.join(".gitconfig"), "[core]\n\tautocrlf = true\n").unwrap();
        // (no committed_bytes_only here: this checks the config isolation on its own)
        let out = SystemNet::checkout_command(&into)
            .env("HOME", &home)
            .env("USERPROFILE", &home)
            .env_remove("XDG_CONFIG_HOME")
            .output()
            .unwrap();
        assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
        assert_eq!(std::fs::read(into.join("mod.toml")).unwrap(), b"id = \"a/b\"\nversion = \"1.0.0\"\n");
    }

    #[test]
    fn a_checkout_keeps_the_committed_bytes_whatever_the_repositorys_attributes_ask() {
        let tmp = crate::testing::Scratch::new("checkout-attributes");
        let run = |dir: &Path, args: &[&str]| {
            std::process::Command::new("git")
                .arg("-C")
                .arg(dir)
                .args(args)
                .env("GIT_CONFIG_GLOBAL", if cfg!(windows) { "NUL" } else { "/dev/null" })
                .env("GIT_CONFIG_NOSYSTEM", "1")
                .output()
                .is_ok_and(|o| o.status.success())
        };
        let src = tmp.path().join("src");
        std::fs::create_dir_all(&src).unwrap();
        if !run(&src, &["init", "-q"]) {
            return; // (no git here)
        }
        // (line ends, $Id$ expansion and a re-encoding the repository asks for, all on the way out)
        let attributes = "*.txt text eol=crlf ident\n*.utf16 working-tree-encoding=UTF-16LE\n";
        std::fs::write(src.join(".gitattributes"), attributes).unwrap();
        std::fs::write(src.join("a.txt"), "one\n$Id$\n").unwrap();
        std::fs::write(src.join("b.utf16"), "plain\n").unwrap();
        assert!(run(&src, &["add", "."]));
        assert!(run(&src, &["-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "x"]));
        let committed = |path: &str| {
            std::process::Command::new("git")
                .arg("-C")
                .arg(&src)
                .args(["cat-file", "blob", &format!("HEAD:{path}")])
                .output()
                .unwrap()
                .stdout
        };
        let into = tmp.path().join("into");
        std::fs::create_dir_all(&into).unwrap();
        assert!(run(&into, &["init", "-q"]));
        assert!(run(&into, &["fetch", "-q", "--", src.to_str().unwrap(), "HEAD"]));
        SystemNet::committed_bytes_only(&into).unwrap();
        let out = SystemNet::checkout_command(&into).output().unwrap();
        assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
        for path in ["a.txt", "b.utf16", ".gitattributes"] {
            assert_eq!(std::fs::read(into.join(path)).unwrap(), committed(path), "{path}");
        }
        assert_eq!(std::fs::read(into.join("a.txt")).unwrap(), b"one\n$Id$\n");
    }

    use super::*;

    #[test]
    fn urls_taken_and_refused() {
        assert!(https_ok("https://example.org/x.lsmod"));
        for no in ["http://example.org/x", "file:///etc/passwd", "https://", "https:///x", "https://a b", "-o x"] {
            assert!(!https_ok(no), "{no}");
        }
        for yes in
            ["https://git.example/a/b.git", "https://git.example/a/b", "git@git.example:a/b.git", "ssh://git@h/a"]
        {
            assert!(git_url_ok(yes), "{yes}");
        }
        for no in ["ext::sh -c x", "file:///x", "http://h/a.git", "-uhack", "git://h/a", "/local/path", "h:a"] {
            assert!(!git_url_ok(no), "{no}");
        }
        assert!(rev_ok("v1.2.0") && rev_ok(&"a".repeat(40)) && !rev_ok("--upload-pack=x") && !rev_ok("a..b"));
    }

    #[test]
    fn ls_remote_read() {
        let text = "ref: refs/heads/trunk\tHEAD\nabc\tHEAD\n111\trefs/tags/v1.0.0\n222\trefs/tags/v1.1.0\n\
                    333\trefs/tags/v1.1.0^{}\n";
        let r = parse_ls_remote(text).unwrap();
        assert_eq!(r.head, "abc");
        assert_eq!(r.branch.as_deref(), Some("trunk"));
        assert_eq!(r.tags, [("v1.0.0".to_owned(), "111".to_owned()), ("v1.1.0".to_owned(), "333".to_owned())]);
        assert!(parse_ls_remote("111\trefs/tags/v1\n").is_none());
    }
}
