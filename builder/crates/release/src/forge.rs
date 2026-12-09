//! The forge's releases (docs/dev/reference/releases.md; the Longshot Launcher's Core/Releases.cs, ReleaseManifest.cs
//! and CdnFetcher.cs, ported): the published releases listed, a channel's newest, and a release's files each with the
//! SHA-256 its signed `SHA256SUMS` gives.
//!
//! The addresses, all anonymous `GET`s over https (no token is ever sent, so no redirect can carry one):
//!
//! ```text
//! https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases?limit=50&page=<n>   the list, 50 a page
//! https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases/tags/<tag>         one release
//! <the asset's browser_download_url>   https://git.magicbean.dev/MagicBeanDev/Longshot/releases/download/<tag>/<file>
//! ```
//!
//! Each is asked of Cloudflare's edge first, `https://git-cdn.magicbean.dev` with the same path (a list kept a minute
//! there; a file served from the forge's R2 store), then of git.magicbean.dev itself when the edge fails. A download
//! asked of git.magicbean.dev carries `cdn=0`, or the forge's own redirect rule would send it back to the edge that
//! just failed; it then redirects to its storage's signed link, which curl follows (https only). Cloudflare's 100 MB
//! limit is on uploads alone: downloads of any size go through the edge. `LONGSHOT_NO_CDN=1` (or the launcher's
//! `LONGSHOT_LAUNCHER_NO_CDN=1`) asks git.magicbean.dev alone.
//!
//! Before all of it, the release mirror (`https://releases.magicbean.dev`, MagicBeanDev/Release's `scripts/mirror.py`,
//! written after each release): `<owner>/<repo>/releases.json`, the published releases as the API lists them in one
//! file, its recent releases' files on the mirror at the forge's paths and the rest linked to the forge. It has no
//! Worker in front, so a request costs nothing, where each of git-cdn's is a paid Worker request. A list it can't give
//! is the API's, a file it can't give the forge's same path (edge first, as above), and a release taken from its list
//! is confirmed with the forge itself before it is installed ([`Forge::still_published`]): a mirror behind the forge
//! may still list a release pulled since. `LONGSHOT_NO_MIRROR=1` (or `LONGSHOT_LAUNCHER_NO_MIRROR=1`) skips it.

use crate::trust::{self, Key};
use crate::{Cancel, FetchError};
use serde_json::Value;
use std::collections::BTreeMap;
use std::path::Path;

/// The forge.
pub const ORIGIN: &str = "https://git.magicbean.dev";
/// Cloudflare's edge in front of its release files and lists.
pub const CDN: &str = "https://git-cdn.magicbean.dev";
/// The release mirror: the releases' list in one file, and their files, with no Worker in front.
pub const MIRROR: &str = "https://releases.magicbean.dev";
/// Seconds the forge has to confirm a release taken from the mirror's list, before the mirror's signed release is
/// taken as it is: an outage of the forge doesn't hold up an install the mirror can serve.
pub const CONFIRM_SECONDS: u64 = 10;
/// The variables that turn the mirror off.
pub const NO_MIRROR_VARIABLES: [&str; 2] = ["LONGSHOT_NO_MIRROR", "LONGSHOT_LAUNCHER_NO_MIRROR"];
/// The repository whose releases these are.
pub const REPO: &str = "MagicBeanDev/Longshot";
/// The query that keeps git.magicbean.dev from redirecting a download to the edge.
pub const NO_REDIRECT: &str = "cdn=0";
/// The variables that turn the edge off.
pub const NO_CDN_VARIABLES: [&str; 2] = ["LONGSHOT_NO_CDN", "LONGSHOT_LAUNCHER_NO_CDN"];
/// The release list's pages read at most (50 a page).
pub const MAX_PAGES: u32 = 20;
/// The largest answer of the API read.
pub const MAX_TEXT: u64 = 16 << 20;
/// The largest file a release may have.
pub const MAX_FILE: u64 = 16 << 30;
/// `SHA256SUMS` and its signature.
pub const SUMS: &str = "SHA256SUMS";
/// `SHA256SUMS.sig`.
pub const SIG: &str = "SHA256SUMS.sig";

/// Why the network did not give what was asked.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct NetError {
    /// Why, in words.
    pub text: String,
    /// It was cancelled.
    pub cancelled: bool,
    /// The HTTP status the server answered with, when it answered with an error.
    pub status: Option<u16>,
}

impl NetError {
    /// An HTTP error answer.
    #[must_use]
    pub fn http(status: u16, text: impl Into<String>) -> NetError {
        NetError { text: text.into(), cancelled: false, status: Some(status) }
    }

    /// A failure.
    #[must_use]
    pub fn new(text: impl Into<String>) -> NetError {
        NetError { text: text.into(), cancelled: false, status: None }
    }
}

/// The network as the forge is asked: curl's ([`crate::curl::Curl`]), or a test's fake server.
pub trait Net {
    /// `url`'s answer as text, at most `max` bytes.
    fn text(&self, url: &str, max: u64) -> Result<String, NetError>;
    /// [`Net::text`], given up after `seconds`: for an answer that is only nice to have.
    fn text_within(&self, url: &str, max: u64, _seconds: u64) -> Result<String, NetError> {
        self.text(url, max)
    }
    /// `url` into the file `to` (made, or emptied first), at most `max` bytes; `progress` told the bytes so far.
    fn download(&self, url: &str, to: &Path, max: u64, progress: &mut dyn FnMut(u64)) -> Result<(), NetError>;
}

/// A release file's or package's link on git.magicbean.dev, on the edge; None for any other link.
#[must_use]
pub fn cdn_of(url: &str) -> Option<String> {
    let path = url.strip_prefix(ORIGIN)?;
    if !path.starts_with('/') {
        return None;
    }
    let parts: Vec<&str> = path.split(['?', '#']).next().unwrap_or("").split('/').collect();
    let release =
        parts.len() > 4 && !parts[1].is_empty() && !parts[2].is_empty() && parts[3..5] == ["releases", "download"];
    (release || path.starts_with("/api/packages/")).then(|| format!("{CDN}{path}"))
}

/// A mirror file's link on git.magicbean.dev (the same path); None for any other link.
#[must_use]
pub fn forge_of(url: &str) -> Option<String> {
    let path = url.strip_prefix(MIRROR)?;
    path.starts_with('/').then(|| format!("{ORIGIN}{path}"))
}

/// Whether the mirror is on (`get`: the environment): not with its own switch off, nor with the edge's
/// ([`NO_CDN_VARIABLES`]), which asks git.magicbean.dev alone.
#[must_use]
pub fn mirror_enabled_by(get: &dyn Fn(&str) -> Option<String>) -> bool {
    Edge::enabled_by(get) && !NO_MIRROR_VARIABLES.iter().any(|v| get(v).is_some_and(|x| x.trim() == "1"))
}

/// A release list's (any page) or a release's (by its tag) link on git.magicbean.dev's API, on the edge; None for any
/// other.
#[must_use]
pub fn list_cdn_of(url: &str) -> Option<String> {
    let path = url.strip_prefix(ORIGIN)?;
    // (asked of the forge itself: not an answer git-cdn may keep, such as whether a release is still published)
    if path.split_once('?').is_some_and(|(_, q)| q.split('&').any(|p| p == NO_REDIRECT)) {
        return None;
    }
    let parts: Vec<&str> = path.split('?').next().unwrap_or("").split('/').collect();
    let ok = |p: &[&str]| p.iter().all(|s| !s.is_empty());
    let list = match parts.as_slice() {
        ["", "api", "v1", "repos", o, r, "releases"] => ok(&[o, r]),
        ["", "api", "v1", "repos", o, r, "releases", "tags", t] => ok(&[o, r, t]),
        _ => false,
    };
    list.then(|| format!("{CDN}{path}"))
}

/// A release file's link as git.magicbean.dev answers it itself, not redirected to the edge: [`NO_REDIRECT`] in its
/// query. Any other link as it is.
#[must_use]
pub fn direct(url: &str) -> String {
    if cdn_of(url).is_none() {
        return url.to_string();
    }
    let (link, fragment) = url.split_at(url.find('#').unwrap_or(url.len()));
    let query = link.split_once('?').map_or("", |(_, q)| q);
    if query.split('&').any(|p| p == NO_REDIRECT) {
        return url.to_string();
    }
    let sep = if link.ends_with('?') {
        ""
    } else if link.contains('?') {
        "&"
    } else {
        "?"
    };
    format!("{link}{sep}{NO_REDIRECT}{fragment}")
}

/// A [`Net`] that asks the edge first, then git.magicbean.dev ([`cdn_of`], [`list_cdn_of`], [`direct`]); with the
/// edge off, git.magicbean.dev alone. `said`: each fall back, for the log.
pub struct Edge<'a> {
    /// The network asked.
    pub inner: &'a dyn Net,
    /// Whether the edge is asked first.
    pub enabled: bool,
    /// Told each time the edge failed and the forge is asked instead.
    pub said: &'a dyn Fn(String),
}

impl Edge<'_> {
    /// Whether the edge is on (`get`: the environment).
    #[must_use]
    pub fn enabled_by(get: &dyn Fn(&str) -> Option<String>) -> bool {
        !NO_CDN_VARIABLES.iter().any(|v| get(v).is_some_and(|x| x.trim() == "1"))
    }
}

impl Net for Edge<'_> {
    fn text(&self, url: &str, max: u64) -> Result<String, NetError> {
        if self.enabled
            && let Some(cdn) = list_cdn_of(url)
        {
            match self.inner.text(&cdn, max) {
                Ok(t) => return Ok(t),
                Err(e) if e.cancelled => return Err(e),
                Err(e) => (self.said)(format!("git-cdn.magicbean.dev failed ({}): trying git.magicbean.dev", e.text)),
            }
        }
        self.inner.text(url, max)
    }

    fn text_within(&self, url: &str, max: u64, seconds: u64) -> Result<String, NetError> {
        // (the deadline on each try: the edge's, then the forge's)
        if self.enabled
            && let Some(cdn) = list_cdn_of(url)
        {
            match self.inner.text_within(&cdn, max, seconds) {
                Ok(t) => return Ok(t),
                Err(e) if e.cancelled => return Err(e),
                Err(e) => (self.said)(format!("git-cdn.magicbean.dev failed ({}): trying git.magicbean.dev", e.text)),
            }
        }
        self.inner.text_within(url, max, seconds)
    }

    fn download(&self, url: &str, to: &Path, max: u64, progress: &mut dyn FnMut(u64)) -> Result<(), NetError> {
        if let Some(forge) = forge_of(url) {
            match self.inner.download(url, to, max, progress) {
                Ok(()) => return Ok(()),
                Err(e) if e.cancelled => return Err(e),
                Err(e) => {
                    (self.said)(format!("releases.magicbean.dev failed ({}): trying the forge's copy", e.text));
                    return self.download(&forge, to, max, progress);
                }
            }
        }
        if self.enabled
            && let Some(cdn) = cdn_of(url)
        {
            match self.inner.download(&cdn, to, max, progress) {
                Ok(()) => return Ok(()),
                Err(e) if e.cancelled => return Err(e),
                Err(e) => (self.said)(format!("git-cdn.magicbean.dev failed ({}): trying git.magicbean.dev", e.text)),
            }
        }
        self.inner.download(&direct(url), to, max, progress)
    }
}

/// A file of a release, as the API lists it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Asset {
    /// Its name.
    pub name: String,
    /// Its download link (https).
    pub url: String,
    /// Its size, as listed.
    pub size: u64,
}

/// A release as the API lists it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Listed {
    /// Its tag: the version.
    pub tag: String,
    /// A draft: CI still making it, or pulled back.
    pub draft: bool,
    /// A pre-release: on no stable channel.
    pub prerelease: bool,
    /// Its files.
    pub assets: Vec<Asset>,
}

impl Listed {
    /// A release of the API's JSON.
    fn of(v: &Value) -> Listed {
        let s = |k: &str| v.get(k).and_then(Value::as_str).unwrap_or("").to_string();
        let flag = |k: &str| v.get(k).and_then(Value::as_bool).unwrap_or(false);
        let assets = v
            .get("assets")
            .and_then(Value::as_array)
            .map(|a| {
                a.iter()
                    .filter_map(|a| {
                        let name = a.get("name")?.as_str()?.to_string();
                        let url = a.get("browser_download_url")?.as_str()?;
                        let size = a.get("size")?.as_u64()?;
                        url.starts_with("https://").then(|| Asset { name, url: url.to_string(), size })
                    })
                    .collect()
            })
            .unwrap_or_default();
        Listed { tag: s("tag_name"), draft: flag("draft"), prerelease: flag("prerelease"), assets }
    }

    /// Its file of this name.
    #[must_use]
    pub fn asset(&self, name: &str) -> Option<&Asset> {
        self.assets.iter().find(|a| a.name == name)
    }
}

/// The releases of a list's JSON (an array of the API's releases).
pub fn parse_list(json: &str) -> Result<Vec<Listed>, String> {
    let v: Value = serde_json::from_str(json).map_err(|e| format!("the release list can't be read: {e}"))?;
    let a = v.as_array().ok_or("the release list is not a list")?;
    Ok(a.iter().map(Listed::of).collect())
}

/// The published releases a channel offers from `list`, newest first, each tag once.
#[must_use]
pub fn on_channel(list: &[Listed], channel: crate::Channel) -> Vec<&Listed> {
    let mut on: Vec<&Listed> = list
        .iter()
        .filter(|r| !r.draft && crate::Channel::of(&r.tag) == Some(channel))
        .filter(|r| channel == crate::Channel::Nightly || !r.prerelease)
        .collect();
    let mut seen = std::collections::BTreeSet::new();
    on.retain(|r| seen.insert(r.tag.clone()));
    // (stable: ties keep the server's order)
    on.sort_by(|a, b| {
        if crate::versions::newer(&a.tag, &b.tag) {
            std::cmp::Ordering::Less
        } else if crate::versions::newer(&b.tag, &a.tag) {
            std::cmp::Ordering::Greater
        } else {
            std::cmp::Ordering::Equal
        }
    });
    on
}

/// A file of a release, with the SHA-256 its signed `SHA256SUMS` gives.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FileRef {
    /// Its name.
    pub name: String,
    /// Its link.
    pub url: String,
    /// Its SHA-256 (hex), SHA256SUMS's.
    pub sha256: String,
    /// Its size, as listed.
    pub size: u64,
}

/// A release whose `SHA256SUMS` a trusted key signed.
#[derive(Clone, Debug)]
pub struct Release {
    /// It as listed.
    pub listed: Listed,
    /// SHA256SUMS: each file's SHA-256.
    pub sums: BTreeMap<String, String>,
}

impl Release {
    /// Its file of this name, when it is both listed and in SHA256SUMS.
    #[must_use]
    pub fn file(&self, name: &str) -> Option<FileRef> {
        let a = self.listed.asset(name)?;
        let sha = self.sums.get(name)?;
        Some(FileRef { name: name.to_string(), url: a.url.clone(), sha256: sha.clone(), size: a.size })
    }

    /// A listed file's link and size (a delta: its SHA-256 the manifest's), when the release lists it.
    #[must_use]
    pub fn listed_file(&self, name: &str) -> Option<&Asset> {
        self.listed.asset(name)
    }
}

/// The forge, asked through a [`Net`], its releases' signatures checked with `keys`.
pub struct Forge<'a> {
    net: &'a dyn Net,
    api: String,
    mirror: bool,
    from_mirror: std::cell::Cell<bool>,
    keys: Vec<Key>,
    cancel: &'a Cancel,
    scratch: std::path::PathBuf,
}

impl<'a> Forge<'a> {
    /// The forge's releases of [`REPO`] through `net`; `scratch`: a folder for small downloads (SHA256SUMS, manifests).
    #[must_use]
    pub fn new(net: &'a dyn Net, keys: Vec<Key>, cancel: &'a Cancel, scratch: &Path) -> Forge<'a> {
        Forge {
            net,
            api: format!("{ORIGIN}/api/v1/repos/{REPO}"),
            mirror: false,
            from_mirror: std::cell::Cell::new(false),
            keys,
            cancel,
            scratch: scratch.to_path_buf(),
        }
    }

    /// The same, the release mirror's list read first when `on` ([`MIRROR`]).
    #[must_use]
    pub fn with_mirror(mut self, on: bool) -> Forge<'a> {
        self.mirror = on;
        self
    }

    /// The mirror's list, or None when it can't be had or has no published release (a mirror not yet written).
    fn mirrored(&self) -> Option<Vec<Listed>> {
        if !self.mirror {
            return None;
        }
        let text = self.net.text(&format!("{MIRROR}/{REPO}/releases.json"), MAX_TEXT).ok()?;
        let list: Vec<Listed> = parse_list(&text).ok()?.into_iter().filter(|r| !r.draft).collect();
        (!list.is_empty() && list.iter().all(|r| !r.tag.is_empty())).then_some(list)
    }

    /// Refuses a release the forge no longer publishes (pulled after a bad build, or back to a draft) that the mirror's
    /// list still had: its old signature is still good, so only the forge can say it is withdrawn. Asked of the forge
    /// itself ([`NO_REDIRECT`]), not of git-cdn's copy; only for a list that came from the mirror. A forge that doesn't
    /// answer says nothing: the mirror's signed release is taken.
    pub fn still_published(&self, tag: &str) -> Result<(), FetchError> {
        if !self.from_mirror.get() {
            return Ok(());
        }
        self.checked()?;
        let url = format!("{}/releases/tags/{tag}?{NO_REDIRECT}", self.api);
        let withdrawn = match self.net.text_within(&url, MAX_TEXT, CONFIRM_SECONDS) {
            Ok(text) => serde_json::from_str::<Value>(&text).is_ok_and(|v| {
                let l = Listed::of(&v);
                l.draft || l.tag != tag
            }),
            Err(e) if e.cancelled => return Err(FetchError::cancelled()),
            Err(e) => e.status == Some(404),
        };
        if withdrawn {
            return Err(FetchError::new("no_such_release", format!("The release {tag} has been withdrawn.")));
        }
        Ok(())
    }

    fn checked(&self) -> Result<(), FetchError> {
        if self.cancel.is_set() { Err(FetchError::cancelled()) } else { Ok(()) }
    }

    fn unreachable(e: NetError) -> FetchError {
        if e.cancelled {
            FetchError::cancelled()
        } else {
            FetchError::new("release_unreachable", format!("git.magicbean.dev did not answer: {}", e.text))
        }
    }

    /// The published releases, every page (drafts left out).
    pub fn list(&self) -> Result<Vec<Listed>, FetchError> {
        self.checked()?;
        if let Some(list) = self.mirrored() {
            self.from_mirror.set(true);
            return Ok(list);
        }
        self.from_mirror.set(false);
        let mut all = Vec::new();
        for page in 1..=MAX_PAGES {
            self.checked()?;
            let url = format!("{}/releases?limit=50&page={page}", self.api);
            let text = match self.net.text(&url, MAX_TEXT) {
                Ok(t) => t,
                Err(e) if page > 1 && !e.cancelled => break,
                Err(e) => return Err(Self::unreachable(e)),
            };
            let got = parse_list(&text).map_err(|e| FetchError::new("release_refused", e))?;
            let n = got.len();
            all.extend(got.into_iter().filter(|r| !r.draft));
            if n < 50 {
                break;
            }
        }
        Ok(all)
    }

    /// A release by its tag, as the API gives it (one the list may not show).
    pub fn by_tag(&self, tag: &str) -> Result<Listed, FetchError> {
        self.checked()?;
        // (asked of the forge's API: nothing of the mirror's left to confirm)
        self.from_mirror.set(false);
        if !crate::versions::is_tag_name(tag) {
            return Err(FetchError::new("no_such_release", format!("{tag:?} is not a version's name")));
        }
        let text = self.net.text(&format!("{}/releases/tags/{tag}", self.api), MAX_TEXT).map_err(|e| {
            if e.cancelled {
                FetchError::cancelled()
            } else {
                FetchError::new(
                    "no_such_release",
                    format!("git.magicbean.dev has no Longshot release {tag}, or did not answer ({})", e.text),
                )
            }
        })?;
        let v: Value = serde_json::from_str(&text)
            .map_err(|e| FetchError::new("release_refused", format!("the release {tag} can't be read: {e}")))?;
        // (the signature says a release is Longshot's, not that it is the one asked for: an answer of another tag is
        // refused, so no older signed release is installed under a newer one's name)
        let listed = Listed::of(&v);
        if listed.tag != tag {
            return Err(FetchError::new(
                "no_such_release",
                format!("git.magicbean.dev answered {tag} with the release {}: not the one asked for", listed.tag),
            ));
        }
        Ok(listed)
    }

    /// A small file into memory, at most `max` bytes.
    fn small(&self, url: &str, max: u64, name: &str) -> Result<Vec<u8>, FetchError> {
        self.checked()?;
        std::fs::create_dir_all(&self.scratch).map_err(|e| FetchError::io(&self.scratch, &e))?;
        let to = self.scratch.join(format!("{name}.part"));
        let got = self.net.download(url, &to, max, &mut |_| {}).map_err(Self::unreachable);
        let bytes = got.and_then(|()| std::fs::read(&to).map_err(|e| FetchError::io(&to, &e)));
        let _ = std::fs::remove_file(&to);
        let bytes = bytes?;
        if bytes.len() as u64 > max {
            return Err(FetchError::new("release_refused", format!("{name} is larger than expected")));
        }
        Ok(bytes)
    }

    /// A release's files checked: its `SHA256SUMS` signed by a trusted key.
    pub fn verified(&self, listed: &Listed) -> Result<Release, FetchError> {
        let tag = &listed.tag;
        let refused = |why: String| FetchError::new("release_refused", format!("The release {tag} is refused: {why}."));
        if listed.draft {
            return Err(refused("it is not published".into()));
        }
        if crate::Channel::of(tag).is_none() {
            return Err(refused("it is no version of Longshot".into()));
        }
        let (Some(sums), Some(sig)) = (listed.asset(SUMS), listed.asset(SIG)) else {
            return Err(refused("it has no signed SHA256SUMS".into()));
        };
        let open = |sums_url: &str, sig_url: &str| -> Result<BTreeMap<String, String>, FetchError> {
            let sums_bytes = self.small(sums_url, trust::MAX_SUMS, SUMS)?;
            let sig_bytes = self.small(sig_url, trust::MAX_SIG, SIG)?;
            trust::open(&sums_bytes, &String::from_utf8_lossy(&sig_bytes), &self.keys).map_err(refused)
        };
        let sums = match (open(&sums.url, &sig.url), forge_of(&sums.url), forge_of(&sig.url)) {
            // (the mirror's pair unreadable, or not a signed pair: the forge's, both together)
            (Err(e), Some(sums_forge), Some(sig_forge)) if e.code != "cancelled" => open(&sums_forge, &sig_forge)?,
            (got, ..) => got?,
        };
        Ok(Release { listed: listed.clone(), sums })
    }

    /// A small file of a release (a manifest) into memory, checked for its size and SHA-256.
    pub fn fetch_small(&self, file: &FileRef, max: u64) -> Result<Vec<u8>, FetchError> {
        // (a size over max from the mirror's list may be its stale one: the forge's copy, judged by its signed SHA-256)
        if file.size > max && forge_of(&file.url).is_none() {
            return Err(FetchError::new("release_refused", format!("{} is larger than expected", file.name)));
        }
        let good = |b: &Vec<u8>| b.len() as u64 == file.size && crate::sha256_hex(b) == file.sha256;
        let bytes = self.small(&file.url, file.size.min(max), &file.name);
        // (the mirror's copy unreadable or not the signed file: the forge's. Its size from the mirror's list may be
        // the stale one, so the forge's copy is taken up to `max` and judged by the signed SHA-256 alone)
        if let Some(forge) = forge_of(&file.url)
            && bytes.as_ref().map_or_else(|e| e.code != "cancelled", |b| !good(b))
        {
            let bytes = self.small(&forge, max, &file.name)?;
            if crate::sha256_hex(&bytes) != file.sha256 {
                return Err(FetchError::new(
                    "release_refused",
                    format!("{} is not the file its release names (SHA-256)", file.name),
                ));
            }
            return Ok(bytes);
        }
        let bytes = bytes?;
        if !good(&bytes) {
            return Err(FetchError::new(
                "release_refused",
                format!("{} is not the file its release names (size or SHA-256)", file.name),
            ));
        }
        Ok(bytes)
    }

    /// The network this forge asks.
    #[must_use]
    pub fn net(&self) -> &dyn Net {
        self.net
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_edge_s_links_and_the_forge_s_own() {
        let file = "https://git.magicbean.dev/MagicBeanDev/Longshot/releases/download/v3.0.0/a.json";
        assert_eq!(
            cdn_of(file).as_deref(),
            Some("https://git-cdn.magicbean.dev/MagicBeanDev/Longshot/releases/download/v3.0.0/a.json")
        );
        assert_eq!(direct(file), format!("{file}?cdn=0"));
        assert_eq!(direct(&format!("{file}?x=1")), format!("{file}?x=1&cdn=0"));
        assert_eq!(direct(&format!("{file}?cdn=0")), format!("{file}?cdn=0"));
        assert_eq!(cdn_of("https://example.com/a/b/releases/download/x/y"), None);
        assert_eq!(direct("https://example.com/f"), "https://example.com/f");
        let list = "https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases?limit=50&page=2";
        assert_eq!(
            list_cdn_of(list).as_deref(),
            Some("https://git-cdn.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases?limit=50&page=2")
        );
        assert!(
            list_cdn_of("https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases/tags/v3.0.0").is_some()
        );
        assert_eq!(list_cdn_of("https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/pulls"), None);
        assert!(!Edge::enabled_by(&|k| (k == "LONGSHOT_LAUNCHER_NO_CDN").then(|| "1".into())));
        assert!(Edge::enabled_by(&|_| None));
    }

    /// A network of fixed answers, each asked URL kept.
    struct Fake {
        texts: BTreeMap<String, Result<String, NetError>>,
        files: BTreeMap<String, Vec<u8>>,
        asked: std::cell::RefCell<Vec<String>>,
    }

    impl Net for Fake {
        fn text(&self, url: &str, _max: u64) -> Result<String, NetError> {
            self.asked.borrow_mut().push(url.to_string());
            self.texts.get(url).cloned().unwrap_or_else(|| Err(err("HTTP 404")))
        }
        fn download(&self, url: &str, to: &Path, _max: u64, _p: &mut dyn FnMut(u64)) -> Result<(), NetError> {
            self.asked.borrow_mut().push(url.to_string());
            let b = self.files.get(url).ok_or_else(|| NetError::new("HTTP 404"))?;
            std::fs::write(to, b).map_err(|e| NetError::new(e.to_string()))
        }
    }

    /// An error of the fake network: "HTTP <status>" with its status, as curl's would have.
    fn err(text: &str) -> NetError {
        match text.strip_prefix("HTTP ").and_then(|c| c.parse().ok()) {
            Some(code) => NetError::http(code, text),
            None => NetError::new(text),
        }
    }

    fn fake(texts: &[(&str, Result<&str, &str>)], files: &[(&str, &[u8])]) -> Fake {
        Fake {
            texts: texts.iter().map(|(u, r)| ((*u).into(), r.map(Into::into).map_err(err))).collect(),
            files: files.iter().map(|(u, b)| ((*u).into(), b.to_vec())).collect(),
            asked: std::cell::RefCell::default(),
        }
    }

    const LIST: &str = "https://releases.magicbean.dev/MagicBeanDev/Longshot/releases.json";
    const TAGS: &str = "https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases/tags";

    #[test]
    fn the_list_comes_from_the_mirror_and_a_release_from_it_is_confirmed_with_the_forge() {
        let one = r#"[{"tag_name":"v4.1.0","draft":false,"prerelease":false,"assets":[]},
                      {"tag_name":"v4.2.0","draft":true,"prerelease":false,"assets":[]}]"#;
        let confirm = format!("{TAGS}/v4.1.0?cdn=0");
        let cancel = Cancel::default();
        let at = |answer: Result<&str, &str>| {
            let net = fake(&[(LIST, Ok(one)), (&confirm, answer)], &[]);
            let forge = Forge::new(&net, vec![], &cancel, Path::new("/nonexistent")).with_mirror(true);
            let list = forge.list().unwrap();
            assert_eq!(list.iter().map(|r| r.tag.as_str()).collect::<Vec<_>>(), ["v4.1.0"]);
            let got = forge.still_published("v4.1.0").map_err(|e| e.text);
            assert_eq!(*net.asked.borrow(), [LIST, confirm.as_str()]); // (the forge itself, the release's own tag)
            got
        };
        at(Ok(r#"{"tag_name":"v4.1.0","draft":false,"prerelease":false,"assets":[]}"#)).unwrap();
        // (pulled since: the forge says 404, or has it as a draft, or answers with another release)
        assert!(at(Err("HTTP 404")).unwrap_err().contains("withdrawn"));
        assert!(at(Ok(r#"{"tag_name":"v4.1.0","draft":true,"prerelease":false,"assets":[]}"#)).is_err());
        assert!(at(Ok(r#"{"tag_name":"v4.0.0","draft":false,"prerelease":false,"assets":[]}"#)).is_err());
        // (a forge that doesn't answer, answers 5xx, or fails with "404" only in its words, says nothing)
        at(Err("timed out")).unwrap();
        at(Err("HTTP 503")).unwrap();
        at(Err("https://git.magicbean.dev/x/v4.0.404: not text")).unwrap();
    }

    #[test]
    fn a_tag_asked_of_the_api_is_not_confirmed_again() {
        let one = r#"[{"tag_name":"v4.1.0","draft":false,"prerelease":false,"assets":[]}]"#;
        let old = r#"{"tag_name":"v3.0.0","draft":false,"prerelease":false,"assets":[]}"#;
        let net = fake(&[(LIST, Ok(one)), (&format!("{TAGS}/v3.0.0"), Ok(old))], &[]);
        let cancel = Cancel::default();
        let forge = Forge::new(&net, vec![], &cancel, Path::new("/nonexistent")).with_mirror(true);
        forge.list().unwrap();
        assert_eq!(forge.by_tag("v3.0.0").unwrap().tag, "v3.0.0");
        forge.still_published("v3.0.0").unwrap();
        assert_eq!(net.asked.borrow().len(), 2); // (the list and the tag: no confirmation)
    }

    #[test]
    fn with_a_cdn_switch_every_request_is_git_magicbean_dev_s() {
        // (as fetch_cmd builds them: the edge and the mirror each by the environment)
        let api = "https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases?limit=50&page=1";
        let one = r#"[{"tag_name":"v4.1.0","draft":false,"prerelease":false,"assets":[]}]"#;
        let cancel = Cancel::default();
        for name in ["LONGSHOT_NO_CDN", "LONGSHOT_LAUNCHER_NO_CDN"] {
            let get = |k: &str| (k == name).then(|| "1".to_string());
            let net = fake(&[(LIST, Ok(one)), (api, Ok(one))], &[]);
            let said = |_: String| {};
            let edge = Edge { inner: &net, enabled: Edge::enabled_by(&get), said: &said };
            let forge =
                Forge::new(&edge, vec![], &cancel, Path::new("/nonexistent")).with_mirror(mirror_enabled_by(&get));
            forge.list().unwrap();
            forge.still_published("v4.1.0").unwrap();
            assert_eq!(*net.asked.borrow(), [api], "{name}");
        }
    }

    #[test]
    fn the_forge_s_copy_is_judged_by_its_signed_sha_256_not_a_stale_listed_size() {
        let mirror = "https://releases.magicbean.dev/MagicBeanDev/Longshot/releases/download/v4.1.0/m.json";
        let edge = "https://git-cdn.magicbean.dev/MagicBeanDev/Longshot/releases/download/v4.1.0/m.json";
        let good = b"the signed manifest".to_vec();
        let net = fake(&[], &[(mirror, b"stale"), (edge, &good)]);
        let said = |_: String| {};
        let e = Edge { inner: &net, enabled: true, said: &said };
        let cancel = Cancel::default();
        let dir = std::env::temp_dir().join(format!("forge-stale-size-test-{}", std::process::id()));
        let forge = Forge::new(&e, vec![], &cancel, &dir);
        // (the mirror's list gave the stale copy's size)
        let file = FileRef { name: "m.json".into(), url: mirror.into(), sha256: crate::sha256_hex(&good), size: 5 };
        assert_eq!(forge.fetch_small(&file, 1 << 20).unwrap(), good);
        // (a listed size over the limit: straight to the forge's copy)
        let big = FileRef { size: 1 << 30, ..file.clone() };
        assert_eq!(forge.fetch_small(&big, 1 << 20).unwrap(), good);
        let bad = FileRef { sha256: crate::sha256_hex(b"other"), ..file };
        assert!(forge.fetch_small(&bad, 1 << 20).is_err());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_cdn_switches_turn_the_mirror_off_too() {
        for name in ["LONGSHOT_NO_CDN", "LONGSHOT_LAUNCHER_NO_CDN", "LONGSHOT_NO_MIRROR", "LONGSHOT_LAUNCHER_NO_MIRROR"]
        {
            assert!(!mirror_enabled_by(&|k| (k == name).then(|| "1".into())), "{name}");
        }
        assert!(mirror_enabled_by(&|_| None));
    }

    #[test]
    fn mirror_bytes_that_fail_their_check_are_the_forge_s() {
        let mirror =
            |n: &str| format!("https://releases.magicbean.dev/MagicBeanDev/Longshot/releases/download/v4.1.0/{n}");
        let edge =
            |n: &str| format!("https://git-cdn.magicbean.dev/MagicBeanDev/Longshot/releases/download/v4.1.0/{n}");
        let good = b"the manifest".to_vec();
        let net = fake(&[], &[(&mirror("m.json"), b"stale manifest"), (&edge("m.json"), &good)]);
        let said = |_: String| {};
        let e = Edge { inner: &net, enabled: true, said: &said };
        let cancel = Cancel::default();
        let dir = std::env::temp_dir().join(format!("forge-retry-test-{}", std::process::id()));
        let forge = Forge::new(&e, vec![], &cancel, &dir);
        let file = FileRef {
            name: "m.json".into(),
            url: mirror("m.json"),
            sha256: crate::sha256_hex(&good),
            size: good.len() as u64,
        };
        assert_eq!(forge.fetch_small(&file, 1 << 20).unwrap(), good);
        assert_eq!(*net.asked.borrow(), [mirror("m.json"), edge("m.json")]);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn without_a_usable_mirror_list_the_api_s() {
        let api = "https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases?limit=50&page=1";
        let forge_list = r#"[{"tag_name":"v4.1.0","draft":false,"prerelease":false,"assets":[]}]"#;
        let cancel = Cancel::default();
        for mirror in [Err("HTTP 404"), Ok("[]"), Ok("<html>"), Ok(r#"[{"tag_name":"v1.0.0","draft":true}]"#)] {
            let net = fake(&[(LIST, mirror), (api, Ok(forge_list))], &[]);
            let forge = Forge::new(&net, vec![], &cancel, Path::new("/nonexistent")).with_mirror(true);
            assert_eq!(forge.list().unwrap()[0].tag, "v4.1.0", "{mirror:?}");
            assert_eq!(*net.asked.borrow(), [LIST, api]);
            forge.still_published("v4.1.0").unwrap(); // (not from the mirror: nothing to confirm, nothing asked)
            assert_eq!(net.asked.borrow().len(), 2);
        }
        // (the mirror off: never asked)
        let net = fake(&[(api, Ok(forge_list))], &[]);
        Forge::new(&net, vec![], &cancel, Path::new("/nonexistent")).list().unwrap();
        assert_eq!(*net.asked.borrow(), [api]);
        assert!(!mirror_enabled_by(&|k| (k == "LONGSHOT_LAUNCHER_NO_MIRROR").then(|| "1".into())));
        assert!(mirror_enabled_by(&|_| None));
    }

    #[test]
    fn a_mirror_file_that_fails_is_the_forge_s_through_the_edge() {
        let mirror = "https://releases.magicbean.dev/MagicBeanDev/Longshot/releases/download/v4.1.0/SHA256SUMS";
        let edge_copy = "https://git-cdn.magicbean.dev/MagicBeanDev/Longshot/releases/download/v4.1.0/SHA256SUMS";
        let dir = std::env::temp_dir().join(format!("forge-mirror-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let to = dir.join("f");
        let net = fake(&[], &[(edge_copy, b"sums")]);
        let said = std::cell::RefCell::new(Vec::new());
        let say = |s: String| said.borrow_mut().push(s);
        let edge = Edge { inner: &net, enabled: true, said: &say };
        edge.download(mirror, &to, 100, &mut |_| {}).unwrap();
        assert_eq!(std::fs::read(&to).unwrap(), b"sums");
        assert_eq!(*net.asked.borrow(), [mirror, edge_copy]);
        assert_eq!(said.borrow().len(), 1);
        // (the mirror's own: asked once, nothing else)
        let net = fake(&[], &[(mirror, b"sums")]);
        let edge = Edge { inner: &net, enabled: true, said: &say };
        edge.download(mirror, &to, 100, &mut |_| {}).unwrap();
        assert_eq!(*net.asked.borrow(), [mirror]);
        let _ = std::fs::remove_dir_all(&dir);
        // (asked of the forge itself: git-cdn isn't asked)
        assert_eq!(list_cdn_of(&format!("{TAGS}/v4.1.0?cdn=0")), None);
        assert_eq!(
            forge_of(mirror).as_deref(),
            Some(mirror.replace("releases.magicbean.dev", "git.magicbean.dev").as_str())
        );
        assert_eq!(forge_of("https://releases.magicbean.dev.evil.example/x"), None);
    }

    #[test]
    fn a_channel_s_releases_newest_first() {
        let r = |tag: &str, draft, pre| Listed { tag: tag.into(), draft, prerelease: pre, assets: vec![] };
        let list = vec![
            r("v3.0.0", false, false),
            r("nightly-10-aaaaaaaa", false, false),
            r("v3.1.0", false, false),
            r("v3.2.0", true, false),
            r("v3.3.0", false, true),
            r("nightly-12-bbbbbbbb", false, false),
            r("v2.0.0", false, false),
        ];
        let tags = |c| on_channel(&list, c).iter().map(|r| r.tag.clone()).collect::<Vec<_>>();
        assert_eq!(tags(crate::Channel::Stable), ["v3.1.0", "v3.0.0"]);
        assert_eq!(tags(crate::Channel::Nightly), ["nightly-12-bbbbbbbb", "nightly-10-aaaaaaaa"]);
    }
}
