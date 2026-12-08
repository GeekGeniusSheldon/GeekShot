//! The system's curl, as every download the builder makes runs it (the runtimes, the tools' store, `mod`'s sources):
//! its options and where it is found. No HTTP client of the builder's own: curl is on every Windows 10 and 11 and on
//! most Linux systems, and it carries the system's certificates. A proxy the environment names (`HTTPS_PROXY`, ...) curl
//! takes itself; Windows' own proxy setting (Settings, Network, Proxy), which curl does not read, is given to it here
//! ([`proxy_args`]), as the Longshot Launcher's downloads before the builder took them over went through it.

use std::path::{Path, PathBuf};

/// curl's options: no .curlrc read (`-q`, first), the URL taken as it is (`--globoff`), HTTPS alone and on every
/// redirect, a few retries, and a download that stalls (under 1 KB/s for a minute) given up, not waited on for ever.
pub const CURL: [&str; 15] = [
    "-q",
    "--globoff",
    "--proto",
    "=https",
    "--proto-redir",
    "=https",
    "-fsSL",
    "--retry",
    "3",
    "--connect-timeout",
    "60",
    "--speed-limit",
    "1024",
    "--speed-time",
    "60",
];

/// The part of [`CURL`] every curl the builder runs starts with: no .curlrc, the URL as it is, HTTPS alone and on
/// every redirect (the store's asks and uploads add their own time limits; perf.rs's POST, which may go to this PC
/// over http, has its own).
pub const CURL_SAFE: &[&str] = CURL.split_at(6).0;

/// The downloader `name` the builder runs: Windows' own curl (`%SystemRoot%\System32\curl.exe`, by its full path:
/// never one beside the program or in the folder it runs in); elsewhere the first on the PATH, its relative and empty
/// entries skipped, and none in `avoid` (the program's folder, the game folder: a file there is not the system's).
pub fn downloader(name: &str, path: Option<std::ffi::OsString>, avoid: &[&Path]) -> Option<PathBuf> {
    if cfg!(windows) {
        let root = std::env::var_os("SystemRoot").map(PathBuf::from)?;
        return Some(root.join("System32").join(format!("{name}.exe"))).filter(|p| p.is_file());
    }
    let same =
        |a: &Path, b: &Path| std::fs::canonicalize(a).ok().is_some_and(|a| Some(a) == std::fs::canonicalize(b).ok());
    std::env::split_paths(&path?)
        .filter(|d| d.is_absolute())
        .filter(|d| !avoid.iter().any(|a| same(d, a)))
        .map(|d| d.join(name))
        .find(|p| p.is_file())
}

/// The environment variables curl takes a proxy from itself: one set, and the system's is not given.
const PROXY_VARS: [&str; 4] = ["https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"];

/// Windows' proxy setting, as the user's Internet Settings have it (`ProxyEnable`, `ProxyServer`, `ProxyOverride`), read
/// once; empty elsewhere, or when the environment names a proxy (curl reads that itself).
fn system_settings() -> &'static (Option<String>, Option<String>, Option<String>) {
    static SETTINGS: std::sync::OnceLock<(Option<String>, Option<String>, Option<String>)> = std::sync::OnceLock::new();
    SETTINGS.get_or_init(|| {
        if !cfg!(windows) || PROXY_VARS.iter().any(|v| std::env::var_os(v).is_some_and(|x| !x.is_empty())) {
            return (None, None, None);
        }
        let (values, _) = crate::sys::user_registry(r"Software\Microsoft\Windows\CurrentVersion\Internet Settings");
        let get = |k: &str| values.iter().find(|(n, _)| n.eq_ignore_ascii_case(k)).map(|(_, v)| v.clone());
        (get("ProxyEnable"), get("ProxyServer"), get("ProxyOverride"))
    })
}

/// What a curl the builder runs for `url` is given for the system's proxy (`--proxy`), placed before the URL: on
/// Windows, the user's proxy setting when it is on, the environment names none, and its bypass list does not skip
/// `url`'s host ([`windows_proxy`]); nothing elsewhere (curl reads the environment's, `NO_PROXY` among it, itself). A
/// redirect keeps the first host's answer. A setup script (PAC) is not read: curl goes direct then, as before.
pub fn proxy_args(url: &str) -> Vec<String> {
    let (enable, server, bypass) = system_settings();
    windows_proxy(host_of(url), enable.as_deref(), server.as_deref(), bypass.as_deref())
        .map_or_else(Vec::new, |p| vec!["--proxy".to_string(), p])
}

/// The host of an `https://` (or other) URL, lower case, without its user, port or path.
fn host_of(url: &str) -> String {
    let rest = url.split_once("://").map_or(url, |(_, r)| r);
    let authority = rest.split(['/', '?', '#']).next().unwrap_or("");
    let host = authority.rsplit_once('@').map_or(authority, |(_, h)| h);
    let host = if let Some(v6) = host.strip_prefix('[') {
        v6.split(']').next().unwrap_or("")
    } else {
        host.split(':').next().unwrap_or("")
    };
    host.to_ascii_lowercase()
}

/// The proxy Windows' setting gives an HTTPS request to `host` (every download the builder makes is one): `enable`
/// (`ProxyEnable`, `1` when on); `server` (`ProxyServer`: one `host:port` for every scheme, or per scheme,
/// `http=...;https=...;socks=...`: the https one, else SOCKS, which Windows uses for a scheme with none; one for http
/// alone leaves HTTPS direct, as Windows does); `bypass` (`ProxyOverride`, `;`-separated: a host, `*` for any
/// characters, `<local>` for a name with no dot), matched as Windows matches them. None: direct.
fn windows_proxy(host: String, enable: Option<&str>, server: Option<&str>, bypass: Option<&str>) -> Option<String> {
    let (Some("1"), Some(server)) = (enable.map(str::trim), server.map(str::trim)) else { return None };
    let host = host.to_ascii_lowercase();
    let per: Vec<(&str, &str)> = server
        .split(';')
        .filter_map(|p| p.split_once('='))
        .map(|(k, v)| (k.trim(), v.trim()))
        .filter(|(_, v)| !v.is_empty())
        .collect();
    let pick = |scheme: &str| per.iter().find(|(k, _)| k.eq_ignore_ascii_case(scheme)).map(|(_, v)| *v);
    let proxy = if per.is_empty() {
        Some(server.to_string()).filter(|s| !s.is_empty() && !s.contains(';'))
    } else {
        pick("https")
            .map(str::to_string)
            .or_else(|| pick("socks").map(|v| format!("socks4://{}", v.trim_start_matches("socks4://"))))
    }?;
    let skipped = bypass.unwrap_or("").split(';').map(str::trim).filter(|r| !r.is_empty()).any(|rule| {
        if rule.eq_ignore_ascii_case("<local>") {
            !host.is_empty() && !host.contains('.') && !host.contains(':')
        } else {
            wildcard(&rule.to_ascii_lowercase(), &host)
        }
    });
    (!skipped).then_some(proxy)
}

/// Whether `text` matches `pattern`, its `*`s any characters (none among them), as a `ProxyOverride` rule.
fn wildcard(pattern: &str, text: &str) -> bool {
    let (p, t) = (pattern.as_bytes(), text.as_bytes());
    let (mut pi, mut ti, mut star, mut mark) = (0, 0, None, 0);
    while ti < t.len() {
        if pi < p.len() && p[pi] == t[ti] {
            pi += 1;
            ti += 1;
        } else if pi < p.len() && p[pi] == b'*' {
            star = Some(pi);
            mark = ti;
            pi += 1;
        } else if let Some(s) = star {
            pi = s + 1;
            mark += 1;
            ti = mark;
        } else {
            return false;
        }
    }
    p[pi..].iter().all(|&c| c == b'*')
}

#[cfg(test)]
mod tests {
    use super::{host_of, wildcard, windows_proxy};

    #[test]
    fn windows_proxy_setting_as_windows_applies_it_to_https() {
        let w = |e: &str, s: &str, b: Option<&str>| windows_proxy("github.com".into(), Some(e), Some(s), b);
        // (off, or nothing named: direct)
        assert_eq!(w("0", "127.0.0.1:7890", None), None);
        assert_eq!(windows_proxy("github.com".into(), Some("1"), None, None), None);
        assert_eq!(w("1", "", None), None);
        // (one for every scheme, as most proxy programs set it)
        assert_eq!(w("1", "127.0.0.1:7890", None).as_deref(), Some("127.0.0.1:7890"));
        // (per scheme: https; else SOCKS; http alone leaves HTTPS direct)
        assert_eq!(w("1", "http=10.0.0.1:80;https=10.0.0.2:443", None).as_deref(), Some("10.0.0.2:443"));
        assert_eq!(w("1", "http=10.0.0.1:80;socks=10.0.0.3:1080", None).as_deref(), Some("socks4://10.0.0.3:1080"));
        assert_eq!(w("1", "http=10.0.0.1:80", None), None);
        assert_eq!(w("1", "ftp=a:1", None), None);
    }

    #[test]
    fn windows_bypass_rules_as_windows_matches_them() {
        let w = |host: &str, b: &str| windows_proxy(host.into(), Some("1"), Some("p:1"), Some(b)).is_none();
        assert!(w("github.com", "localhost;github.com"));
        assert!(w("raw.githubusercontent.com", "*.githubusercontent.com"));
        assert!(!w("githubusercontent.com.evil", "*.githubusercontent.com"));
        assert!(w("10.1.2.3", "10.*"));
        assert!(!w("110.1.2.3", "10.*"));
        assert!(w("nas", "<local>"));
        assert!(!w("nas.lan", "<local>"));
        assert!(w("GitHub.COM", "github.com"), "any case");
        assert!(!w("github.com", "gitlab.com;<local>"));
    }

    #[test]
    fn a_urls_host() {
        assert_eq!(host_of("https://raw.githubusercontent.com/NVIDIA/DLSS/x"), "raw.githubusercontent.com");
        assert_eq!(host_of("https://user@Host.example:8443/a?b"), "host.example");
        assert_eq!(host_of("https://[::1]:8080/x"), "::1");
        assert!(wildcard("a*c", "abbbc") && !wildcard("a*c", "abd"));
    }
}
