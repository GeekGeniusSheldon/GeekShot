//! Mod sources: the URLs the player added, what each is (a repo of many mods or a single mod), and what each offers.
//!
//! A source is one of:
//!
//! - **a git URL** (`https://…/x.git`, a forge's repository page, `git@host:path`, `ssh://…`), fetched shallow: with
//!   `longshot-repo.json` (and its `.sig`) at its root it is a repo; with `mod.toml` at its root, or at the folder
//!   `path` names (`--path`, or `?path=sub/dir` in the URL), a single mod;
//! - **an HTTPS URL to a `longshot-repo.json`** (a static site): a repo, its signature at the same URL + `.sig`;
//! - **an HTTPS URL to an `.lsmod`**: a single mod with one release, a new release when the URL's content changes.
//!
//! A single git mod's releases are its tags: a tag named as a version (`v1.2.0`, `1.2.0`) is that version, any other
//! tag the version its `mod.toml` has at that commit (the newest [`TAGS_MAX`] tags). With "follow the branch" the
//! default branch's newest commit is offered too, as a pre-release. A single mod's releases carry the content hash
//! of their files, computed here, so what is installed later is checked against what was listed; it has no
//! signature ("not from a repo").
//!
//! Where it is kept, per PC beside the store (as the launcher kept its repos per launcher, not per profile), all
//! under the builder's cache folder:
//!
//! - `<cache>/mods/sources.json`: `{"v": 1, "sources": [Source...]}` in the player's order;
//! - `<cache>/mods/sources/<16 hex of the source's SHA-256>/listing-2.json`: what the source offered at its last
//!   fetch (its mods as a repo index lists them, [`Listing`]); a single git mod's releases by commit are kept there
//!   too, so a refresh fetches only new tags. Its releases say what they need (`requires`, `game_builds`), which a
//!   builder from before them refuses to read: those builders keep their own `listing.json` beside it, never
//!   written here. One that only has that older file is read from it until its next fetch, its releases by commit
//!   and its content hash left out, so that fetch reads every tag (and an `.lsmod`) again with what it needs.
//!
//! - `<cache>/mods/defaults.json`: `{"v": 1, "added": [URL...]}`, the default repos ([`repo::DEFAULT_REPOS`]) added
//!   already.
//!
//! A default repo is added once, at the end of the list, the first time the sources are read without it and it was
//! never added before: its key is the built-in one (never asked for), and its listing is fetched the first time the
//! sources or their mods are listed. The player may remove it like any source; `defaults.json` remembers it was
//! added, so it does not come back, and `source add` with its URL adds it again (still with its built-in key). Only
//! its key is special: what it offers is installed through the same review and permissions as any source's.
//!
//! A default repo that moved keeps its former URLs ([`repo::DefaultRepo::former`]): a source at one of them is the
//! repo, moved to its URL when the sources are read (its key, name and place in the order kept, fetched again there),
//! and `defaults.json` naming one names the repo, so a removed one stays removed. A mod installed from it is found at
//! the URL it has now.
//!
//! Two sources may offer the same mod id: the player's source order decides which one is used, and the clash is shown
//! ([`Offered::clash`]); releases of two sources are never mixed.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use mod_store::Data;

use crate::download::DOWNLOAD_MAX;
use crate::net::{Net, NetError, Watch};
use crate::ops::OpError;
use crate::repo::{self, FileRef, GitPin, Release, RepoMod};

// What a mod may weigh. Nothing of a mod's files is held in memory (but its `mod.toml`): a download is written to a
// file of the cache as it arrives, a package unpacked from that file into a scratch folder, and the files put in the
// store or the profile from there. A download, and a fetched mod's files together (a package's, a git checkout's), are
// at most `download::DOWNLOAD_MAX` (8 GiB). A mod from the player's own disk (`mod add`'s package or folder, and
// `mod import`'s emulator-layout folder or `.zip`; a 7z or RAR is extracted first) has no byte limit: only its disk's
// room, found first (`import::Converted::write`). Everywhere each file is at most `mod_store::FILE_MAX`, an archive
// keeps its reader's checks (each entry's ratio, its declared size against what it unpacks to, its path), and a mod's
// files are counted by [`crate::files::FILES_MAX`], its `mod.toml` among them.
/// The most tags of a single git mod read as releases (the newest).
pub const TAGS_MAX: usize = 32;
/// The most sources a player may add.
pub const SOURCES_MAX: usize = 200;

/// What a source is.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Kind {
    /// A repo: an index of many mods, signed.
    Repo,
    /// A single mod.
    Mod,
}

impl Kind {
    /// Its name as `sources` gives it.
    #[must_use]
    pub fn name(self) -> &'static str {
        match self {
            Self::Repo => "repo",
            Self::Mod => "mod",
        }
    }
}

/// One source the player added.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Source {
    /// Its URL, as added (without `?path=`).
    pub url: String,
    /// A single git mod's folder in the repository.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub path: Option<String>,
    /// What it is.
    pub kind: Kind,
    /// Its name: the repo's, or the mod's.
    pub name: String,
    /// A repo's accepted key (base64).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub key: Option<String>,
    /// A single git mod: its default branch's newest commit offered as a pre-release.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub follow_branch: bool,
    /// The last good fetch's time (RFC 3339).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub fetched: Option<String>,
    /// Why the last fetch failed, when it did (the listing before it is still used).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub error: Option<String>,
}

/// The default repos: [`repo::DEFAULT_REPOS`] (in this crate's tests, the test's own, set with `set_test_defaults`:
/// none unless it does).
#[must_use]
pub fn defaults() -> Vec<repo::DefaultRepo> {
    #[cfg(test)]
    return TEST_DEFAULTS.with(|d| d.borrow().clone());
    #[cfg(not(test))]
    repo::DEFAULT_REPOS.to_vec()
}

#[cfg(test)]
thread_local! {
    static TEST_DEFAULTS: std::cell::RefCell<Vec<repo::DefaultRepo>> = const { std::cell::RefCell::new(Vec::new()) };
}

/// This test thread's default repos.
#[cfg(test)]
pub(crate) fn set_test_defaults(d: Vec<repo::DefaultRepo>) {
    TEST_DEFAULTS.with(|t| *t.borrow_mut() = d);
}

/// The default repo a source's URL names: its URL now, or one it had before.
fn default_of(url: &str, path: Option<&str>) -> Option<repo::DefaultRepo> {
    defaults().into_iter().find(|d| path.is_none() && (d.url == url || d.former.contains(&url)))
}

/// The key built in for a source: a default repo's (at its URL now or a former one).
#[must_use]
pub fn built_in_key(url: &str, path: Option<&str>) -> Option<String> {
    default_of(url, path).map(|d| d.key.to_owned())
}

/// A source's URL now: a default repo's former URL moved to the one it has now, any other URL as it is.
#[must_use]
pub fn moved(url: &str, path: Option<&str>) -> String {
    default_of(url, path).map_or_else(|| url.to_owned(), |d| d.url.to_owned())
}

/// `defaults.json`: the default repos added already (a removed one stays removed).
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct DefaultsFile {
    v: u32,
    added: Vec<String>,
}

/// `sources.json`.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct SourcesFile {
    /// The format: 1.
    pub v: u32,
    /// The sources in the player's order.
    pub sources: Vec<Source>,
}

/// The listing's file ([`Listing`]); [`LEGACY_LISTING`] is the one of the builders from before releases said what
/// they need.
const LISTING: &str = "listing-2.json";
const LEGACY_LISTING: &str = "listing.json";

/// What a source offered at its last fetch.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct Listing {
    /// Its mods, as a repo index lists them.
    pub mods: Vec<RepoMod>,
    /// A single git mod's releases by commit (what a refresh needs not fetch again).
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub commits: BTreeMap<String, Release>,
    /// An `.lsmod` source's content hash at its last fetch.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub content: Option<String>,
}

/// Where a source's bytes come from, by its URL.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Origin {
    /// A git repository (and a single mod's folder in it).
    Git {
        /// The repository's URL.
        url: String,
        /// The mod's folder.
        path: Option<String>,
    },
    /// A `longshot-repo.json` over HTTPS.
    RepoFile(String),
    /// An `.lsmod` over HTTPS.
    Package(String),
}

/// What a URL (and a path given beside it) is, or why it is refused.
pub fn origin(url: &str, path: Option<&str>) -> Result<Origin, OpError> {
    let url = url.trim();
    let (bare, query) = url.split_once('?').map_or((url, None), |(b, q)| (b, Some(q)));
    let from_query = query.and_then(|q| q.split('&').find_map(|kv| kv.strip_prefix("path="))).map(str::to_owned);
    if let (Some(a), Some(b)) = (path, from_query.as_deref())
        && a.trim_matches('/') != b.trim_matches('/')
    {
        return Err(OpError::new("bad_args", "two different paths: the URL's ?path= and --path"));
    }
    let path = path.map(str::to_owned).or(from_query).map(|p| p.trim_matches('/').to_owned()).filter(|p| !p.is_empty());
    if let Some(p) = &path
        && !repo::sub_path_ok(p)
    {
        return Err(OpError::new("bad_args", format!("{p}: not a folder inside the repository")));
    }
    let lower = bare.to_ascii_lowercase();
    if crate::net::https_ok(url) && path.is_none() {
        if lower.ends_with(&format!("/{}", repo::INDEX)) {
            return Ok(Origin::RepoFile(url.to_owned()));
        }
        if lower.ends_with(".lsmod") {
            return Ok(Origin::Package(url.to_owned()));
        }
    }
    if crate::net::git_url_ok(bare) {
        return Ok(Origin::Git { url: bare.trim_end_matches('/').to_owned(), path });
    }
    Err(OpError::refused(format!(
        "{url}: not a source (a git URL, or an https:// URL to a {} or an .lsmod)",
        repo::INDEX
    )))
}

/// What a fetch found.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Found {
    /// What the source is.
    pub kind: Kind,
    /// Its name.
    pub name: String,
    /// A repo's key (base64), as its index names it.
    pub key: Option<String>,
    /// What it offers.
    pub listing: Listing,
}

/// A fetch's tools: the network, a scratch folder (emptied after), the caller's watch.
pub struct Fetcher<'a> {
    /// The network.
    pub net: &'a dyn Net,
    /// A folder the fetch may fill (git checkouts); removed after.
    pub scratch: PathBuf,
    /// The cancel flag and the progress.
    pub watch: &'a Watch<'a>,
}

/// A network error as an op's.
pub fn net_error(e: NetError) -> OpError {
    match e {
        NetError::Cancelled => OpError::new("cancelled", "cancelled"),
        NetError::Refused(_) => OpError::refused(e.to_string()),
        NetError::NoSpace(..) => OpError::new("no_space", e.to_string()),
        NetError::TooBig(..) | NetError::Failed(_) => OpError::new("network", e.to_string()),
    }
}

/// A repo index error as an op's.
fn repo_error(e: repo::RepoError) -> OpError {
    match e {
        repo::RepoError::Bad(_) => OpError::new("failed", e.to_string()),
        repo::RepoError::Signature(_) => OpError::new("signature", e.to_string()),
        repo::RepoError::KeyChanged { .. } => OpError::new("key_changed", e.to_string()),
    }
}

impl Fetcher<'_> {
    fn check(&self) -> Result<(), OpError> {
        if (self.watch.cancelled)() { Err(OpError::new("cancelled", "cancelled")) } else { Ok(()) }
    }

    fn sub(&self, name: &str) -> Result<PathBuf, OpError> {
        let dir = self.scratch.join(name);
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).map_err(|e| OpError::new("failed", format!("{}: {e}", dir.display())))?;
        Ok(dir)
    }

    /// The source fetched: what it is and what it offers. `key`: the repo key accepted (`None` when adding: the
    /// index's own key, shown for the player to accept). `before`: the last listing (a single git mod's releases by
    /// commit are reused).
    pub fn fetch(
        &self,
        origin: &Origin,
        key: Option<&str>,
        follow_branch: bool,
        before: Option<&Listing>,
    ) -> Result<Found, OpError> {
        let found = match origin {
            Origin::RepoFile(url) => {
                let bytes = self.net.get(url, repo::INDEX_MAX, self.watch).map_err(net_error)?;
                let sig = self.net.get(&format!("{url}.sig"), repo::SIG_MAX, self.watch).map_err(net_error)?;
                repo_found(&bytes, &sig, key)
            }
            Origin::Package(url) => self.fetch_package(url),
            Origin::Git { url, path } => self.fetch_git(url, path.as_deref(), key, follow_branch, before),
        };
        let _ = std::fs::remove_dir_all(&self.scratch);
        found
    }

    /// An `.lsmod` source fetched: its package downloaded into the scratch folder and read there. (A function of its
    /// own, so a failure on the way returns to [`Self::fetch`], which empties the scratch folder whatever happened.)
    fn fetch_package(&self, url: &str) -> Result<Found, OpError> {
        let dir = self.sub("package")?;
        let got = self.net.download(url, DOWNLOAD_MAX, &dir, self.watch).map_err(net_error)?;
        let m = read_package_file(&got.path, &dir, &download_limits(), Some(DOWNLOAD_MAX), self.watch.cancelled)?;
        let release = Release { files: vec![FileRef { url: url.to_owned() }], ..m.release(got.size) };
        let listing = Listing { content: Some(release.sha256.clone()), ..Listing::default() };
        Ok(Found {
            kind: Kind::Mod,
            name: m.name.clone(),
            key: None,
            listing: Listing { mods: vec![m.offer(vec![release])], ..listing },
        })
    }

    fn fetch_git(
        &self,
        url: &str,
        path: Option<&str>,
        key: Option<&str>,
        follow_branch: bool,
        before: Option<&Listing>,
    ) -> Result<Found, OpError> {
        let remote = self.net.git_remote(url).map_err(net_error)?;
        self.check()?;
        let head_dir = self.sub("head")?;
        let head = self.net.git_fetch(url, &remote.head, &head_dir, self.watch).map_err(net_error)?;
        if path.is_none() && head_dir.join(repo::INDEX).is_file() {
            let bytes = read_capped(&head_dir.join(repo::INDEX), repo::INDEX_MAX)?;
            let sig = read_capped(&head_dir.join(repo::SIG), repo::SIG_MAX)
                .map_err(|_| OpError::new("signature", format!("{url}: {} without {}", repo::INDEX, repo::SIG)))?;
            return repo_found(&bytes, &sig, key);
        }
        let at = |dir: &Path| path.map_or_else(|| dir.to_path_buf(), |p| dir.join(p));
        if !api::manifest::file::has(&at(&head_dir)) {
            return Err(OpError::new(
                "not_found",
                format!(
                    "{url}: neither a repo ({} at its root) nor a mod (mod.toml at {})",
                    repo::INDEX,
                    path.map_or_else(|| "its root".to_owned(), |p| format!("{p}/"))
                ),
            ));
        }
        let pin =
            |commit: &str| GitPin { url: url.to_owned(), commit: commit.to_owned(), path: path.map(str::to_owned) };
        let head_mod = read_folder(&at(&head_dir), Some(DOWNLOAD_MAX), self.watch.cancelled)?;
        let mut commits = BTreeMap::new();
        let mut releases: Vec<Release> = Vec::new();
        // (the newest tags: a tag named as a version sorted by it, the rest after in the remote's order)
        let mut tags = remote.tags.clone();
        tags.sort_by_key(|(t, _)| std::cmp::Reverse(tag_version(t)));
        for (n, (tag, commit)) in tags.iter().take(TAGS_MAX).enumerate() {
            self.check()?;
            (self.watch.progress)(n as u64, tags.len().min(TAGS_MAX) as u64);
            let known = before
                .and_then(|b| b.commits.get(commit))
                .filter(|r| r.git.as_ref().is_some_and(|g| g == &pin(commit)));
            let mut release = match known {
                Some(r) => r.clone(),
                None if *commit == head => Release { git: Some(pin(commit)), ..head_mod.release(head_mod.size) },
                None => {
                    let dir = self.sub(&format!("tag{n}"))?;
                    let got = self.net.git_fetch(url, commit, &dir, self.watch).map_err(net_error)?;
                    let m = match read_folder(&at(&dir), Some(DOWNLOAD_MAX), self.watch.cancelled) {
                        Ok(m) => m,
                        // (a tag without the mod, or with a manifest this builder refuses, is no release)
                        Err(_) => continue,
                    };
                    let _ = std::fs::remove_dir_all(&dir);
                    Release { git: Some(pin(&got)), ..m.release(m.size) }
                }
            };
            commits.insert(commit.clone(), release.clone());
            if let Some(v) = tag_version(tag) {
                release.version = v.to_string();
            }
            if !releases.iter().any(|r| r.version == release.version) {
                releases.push(release);
            }
        }
        if follow_branch && !releases.iter().any(|r| r.git.as_ref().is_some_and(|g| g.commit == head)) {
            let mut r = Release { git: Some(pin(&head)), prerelease: true, ..head_mod.release(head_mod.size) };
            // (a pre-release's version may be a tag's already: it is still a pre-release of its own)
            if releases.iter().any(|x| x.version == r.version) {
                r.version = format!("{}-{}", r.version, &head[..head.len().min(12)]);
            }
            releases.insert(0, r);
        }
        for r in &releases {
            repo::check_release(r).map_err(|e| OpError::new("failed", format!("{url}: {}: {e}", r.version)))?;
        }
        Ok(Found {
            kind: Kind::Mod,
            name: head_mod.name.clone(),
            key: None,
            listing: Listing { mods: vec![head_mod.offer(releases)], commits, content: None },
        })
    }
}

/// A repo found: its index checked, its signature verified with the accepted key (or, when adding, its own key,
/// for the player to accept), and the key the index names kept.
fn repo_found(bytes: &[u8], sig: &[u8], key: Option<&str>) -> Result<Found, OpError> {
    let file = repo::parse(bytes).map_err(repo_error)?;
    let key = match key {
        Some(k) => {
            repo::check_key(&file, k).map_err(repo_error)?;
            k
        }
        None => file.key.as_str(),
    };
    repo::verify(bytes, sig, key).map_err(repo_error)?;
    Ok(Found {
        kind: Kind::Repo,
        name: file.name.clone(),
        key: Some(file.key.clone()),
        listing: Listing { mods: file.mods, ..Listing::default() },
    })
}

/// A version a tag's name says: `v1.2.0` or `1.2.0`.
fn tag_version(tag: &str) -> Option<api::manifest::Version> {
    api::manifest::Version::parse(tag.strip_prefix('v').unwrap_or(tag), false)
}

/// A mod read from its files: its manifest and content hash.
#[derive(Debug, Clone)]
pub struct ModBundle {
    /// Its id.
    pub id: String,
    /// Its name.
    pub name: String,
    /// Its version.
    pub version: String,
    /// The API's major version it was made for (0: not said).
    pub api: u32,
    /// Its permissions.
    pub permissions: Vec<String>,
    /// Whether it changes code (hook sites, ExeFS patches): a change of it needs a build.
    pub code: bool,
    /// The API's minor number it was made for (`None`: not said).
    pub api_minor: Option<u32>,
    /// Its content hash.
    pub sha256: String,
    /// Its files' bytes together.
    pub size: u64,
    /// Its `dependencies`, as `mod.toml` writes them.
    pub dependencies: Vec<String>,
    /// Its `requires`: the API features it cannot run without.
    pub requires: Vec<String>,
    /// Its `game.builds` (`["*"]`: every build).
    pub game_builds: Vec<String>,
    /// Its licence.
    pub licence: Option<String>,
    /// Its manifest's `description`.
    pub description: Option<String>,
    /// Its manifest's `sourceCode`.
    pub source_code: Option<String>,
    /// Its shipped files: each one's path in the mod and where its bytes are (a file of a folder, never read into
    /// memory but `mod.toml`).
    pub files: Vec<(String, Data)>,
}

impl ModBundle {
    /// Of shipped files: the manifest (`mod.toml`) read with the manifest reader (a
    /// player's mod), the content hash computed (a file's bytes read in parts).
    pub fn of(files: Vec<(String, Data)>) -> Result<Self, OpError> {
        Self::of_watched(files, &|| false)
    }

    /// [`Self::of`], given up (`cancelled`) when the caller cancels: looked at between the files and between the
    /// parts of each file hashed, a mod of 8 GiB taking a while.
    pub fn of_watched(files: Vec<(String, Data)>, cancelled: &dyn Fn() -> bool) -> Result<Self, OpError> {
        use api::manifest::file;
        let (_, manifest) = files.iter().find(|(r, _)| r == file::NAME).ok_or_else(|| {
            // (a mod of the older format says so, rather than that its manifest is missing)
            if files.iter().any(|(r, _)| api::manifest::file::is_old_name(r)) {
                OpError::new("failed", api::manifest::file::OLD_FORMAT)
            } else {
                OpError::new("failed", "no mod.toml at the mod's root")
            }
        })?;
        let manifest = match manifest {
            Data::Bytes(b) => b.clone(),
            Data::File(p) => read_capped(p, api::loader::MANIFEST_MAX as u64)?,
        };
        let m = api::manifest::parse_toml(&manifest, api::manifest::Reader::Player)
            .map_err(|e| OpError::new("failed", crate::moddir::refusal(&e)))?;
        let mut digests = Vec::with_capacity(files.len());
        let mut size = 0u64;
        let mut buf = vec![0u8; 1 << 16];
        for (_, d) in &files {
            let (digest, n) = match d {
                Data::Bytes(b) => (mods_stamp::hex(&mods_stamp::sha256(b)), b.len() as u64),
                Data::File(p) => crate::hash::of_file_watched(p, &mut buf, cancelled).map_err(|e| {
                    if cancelled() {
                        OpError::new("cancelled", "cancelled")
                    } else {
                        OpError::new("failed", e.to_string())
                    }
                })?,
            };
            digests.push(digest);
            size = size.saturating_add(n);
        }
        let sha256 = mods_stamp::tree_hash_of_digests(
            files.iter().map(|(r, _)| r.as_str()).zip(digests.iter().map(String::as_str)),
        );
        // (the dependencies as written: the manifest reader has them parsed, the listing keeps their text)
        let raw = file::to_value(&manifest).unwrap_or_default();
        let dependencies = raw["dependencies"]
            .as_array()
            .map(|a| a.iter().filter_map(|d| d.as_str().map(str::to_owned)).collect())
            .unwrap_or_default();
        let code = m.sites > 0
            || files.iter().any(|(r, _)| r.split('/').next().is_some_and(|t| t.eq_ignore_ascii_case("exefs")));
        Ok(Self {
            id: m.id.clone(),
            name: m.name.clone(),
            version: m.version.to_string(),
            api: m.api.map_or(0, |(major, _)| major),
            api_minor: m.api.map(|(_, minor)| minor),
            permissions: m.permissions.iter().map(ToString::to_string).collect(),
            code,
            sha256,
            size,
            dependencies,
            requires: m.requires.clone(),
            game_builds: m.builds.clone(),
            licence: m.license.clone(),
            description: m.description.clone(),
            source_code: m.source_code.clone(),
            files,
        })
    }

    /// Its release (no git or files yet), `size` its download's bytes.
    #[must_use]
    pub fn release(&self, size: u64) -> Release {
        Release {
            version: self.version.clone(),
            api: self.api,
            api_minor: self.api_minor,
            sha256: self.sha256.clone(),
            size,
            permissions: self.permissions.clone(),
            replaces_game_files: self.files.iter().any(|(p, _)| crate::tier::replaces_game_file(p)),
            dependencies: self.dependencies.clone(),
            requires: self.requires.clone(),
            // (every build is written as none: what an index leaves out)
            game_builds: if self.game_builds == ["*"] { Vec::new() } else { self.game_builds.clone() },
            licence: self.licence.clone(),
            ..Release::default()
        }
    }

    /// Its offer with these releases.
    #[must_use]
    pub fn offer(&self, releases: Vec<Release>) -> RepoMod {
        RepoMod {
            id: self.id.clone(),
            name: Some(self.name.clone()),
            description: self.description.clone(),
            source_code: self.source_code.clone(),
            releases,
            ..RepoMod::default()
        }
    }
}

fn read_capped(path: &Path, max: u64) -> Result<Vec<u8>, OpError> {
    let len = std::fs::metadata(path).map_err(|e| OpError::new("failed", format!("{}: {e}", path.display())))?.len();
    if len > max {
        return Err(OpError::new("failed", format!("{}: larger than {max} bytes", path.display())));
    }
    std::fs::read(path).map_err(|e| OpError::new("failed", format!("{}: {e}", path.display())))
}

/// A mod's folder read: its shipped files ([`crate::files::shipped`]), each at most `mod_store::FILE_MAX` bytes, at
/// most `max` bytes together (`None`: any, the player's own disk), never read into memory (but `mod.toml`): the
/// bundle's files are the folder's, which must stay until they are put.
pub fn read_folder(dir: &Path, max: Option<u64>, cancelled: &dyn Fn() -> bool) -> Result<ModBundle, OpError> {
    let shipped = crate::files::shipped(dir).map_err(|e| OpError::new("failed", e.to_string()))?;
    let mut files = Vec::with_capacity(shipped.len());
    let mut total = 0u64;
    for f in shipped {
        let len =
            std::fs::metadata(&f.path).map_err(|e| OpError::new("failed", format!("{}: {e}", f.path.display())))?.len();
        if len > mod_store::FILE_MAX {
            return Err(OpError::new(
                "failed",
                format!("{}: larger than {} bytes", f.path.display(), mod_store::FILE_MAX),
            ));
        }
        total = total.saturating_add(len);
        if let Some(max) = max.filter(|&m| total > m) {
            return Err(OpError::new("failed", format!("{}: more than {max} bytes", dir.display())));
        }
        files.push((f.rel, Data::File(f.path)));
    }
    ModBundle::of_watched(files, cancelled)
}

/// What a package downloaded may hold: the archive reader's defaults (each entry at most `mod_store::FILE_MAX`, the
/// ratio, the names), at most [`DOWNLOAD_MAX`] unpacked.
#[must_use]
pub fn download_limits() -> content::archive::Limits {
    content::archive::Limits { max_total: DOWNLOAD_MAX, ..content::archive::Limits::default() }
}

/// A package (an `.lsmod`, or a `.zip` of a mod's folder) read from its file `path` with the game's package reader and
/// `limits`: its shipped files chosen by their names in the archive, as a package's files are named (its one top
/// folder holding the manifest, when the manifest is not at its root, is the mod: the other entries beside it, a
/// `__MACOSX/` of `._` files, are not the mod's and never choose), each unpacked into a file of its own in `scratch`
/// (a folder of the cache: refused first, `no_space`, when its disk has no room for them), named by its place in
/// the archive, never by its name: the bundle's files keep the archive's names as they are, which a folder on a disk
/// that ignores case would not (`assets/a` and `Assets/b` in one folder). At most `max` bytes together. The bundle's
/// files are in `scratch`, which must stay until they are put. `cancelled` is looked at as each part is unpacked and
/// hashed.
pub fn read_package_file(
    path: &Path,
    scratch: &Path,
    limits: &content::archive::Limits,
    max: Option<u64>,
    cancelled: &dyn Fn() -> bool,
) -> Result<ModBundle, OpError> {
    let bad = |e: &dyn std::fmt::Display| OpError::new("failed", format!("not a mod package: {e}"));
    let gone = || OpError::new("cancelled", "cancelled");
    // (the archive closed before its file is removed: Windows removes no open file)
    let a = content::archive::Archive::open(path, Some(limits)).map_err(|e| bad(&e))?;
    let mut entries: Vec<(String, usize)> = Vec::new();
    for i in 0..a.count() {
        if a.is_folder(i) {
            continue;
        }
        let name = a.name(i).unwrap_or_default().to_owned();
        if !build_core::fsx::relative_ok(&name) {
            return Err(bad(&format!("an entry named {name}")));
        }
        entries.push((name, i));
    }
    // (a zip of the mod's folder: its one top folder, holding the manifest, is the mod; chosen by the names that ship)
    let manifest = |n: &str| api::manifest::file::is_name(n);
    let ships = |n: &str| crate::files::ships(n);
    let prefix = if entries.iter().any(|(n, _)| manifest(n)) {
        String::new()
    } else {
        match entries.iter().find_map(|(n, _)| n.split_once('/').filter(|(_, r)| manifest(r)).map(|(t, _)| t)) {
            Some(top) if entries.iter().filter(|(n, _)| ships(n)).all(|(n, _)| n.starts_with(&format!("{top}/"))) => {
                format!("{top}/")
            }
            _ => String::new(),
        }
    };
    let chosen: Vec<(String, usize)> = entries
        .into_iter()
        .filter_map(|(n, i)| n.strip_prefix(&prefix).map(|r| (r.to_owned(), i)))
        .filter(|(r, _)| ships(r))
        .collect();
    let size = chosen.iter().fold(0u64, |sum, (_, i)| sum.saturating_add(a.size(*i)));
    if let Some(max) = max.filter(|&m| size > m) {
        return Err(OpError::new("failed", format!("{}: more than {max} bytes", path.display())));
    }
    std::fs::create_dir_all(scratch).map_err(|e| OpError::new("failed", format!("{}: {e}", scratch.display())))?;
    let no_space = |free: u64| {
        OpError::new(
            "no_space",
            format!("{}: unpacks to {size} bytes, {free} free on the cache's disk", path.display()),
        )
    };
    if let Some(free) = game_files::disk::free_bytes(scratch).filter(|&f| f < size) {
        return Err(no_space(free));
    }
    let mut files = Vec::with_capacity(chosen.len());
    for (n, (rel, i)) in chosen.into_iter().enumerate() {
        if cancelled() {
            return Err(gone());
        }
        let to = scratch.join(format!("{n}.file"));
        let mut out =
            std::fs::File::create_new(&to).map_err(|e| OpError::new("failed", format!("{}: {e}", to.display())))?;
        let mut full = false;
        let got = a.extract(i, &mut |chunk| {
            if cancelled() {
                return Err(std::io::Error::other("cancelled"));
            }
            std::io::Write::write_all(&mut out, chunk).inspect_err(|e| {
                full = e.kind() == std::io::ErrorKind::StorageFull;
            })
        });
        if let Err(e) = got {
            return Err(if cancelled() {
                gone()
            } else if full {
                no_space(game_files::disk::free_bytes(scratch).unwrap_or(0))
            } else {
                bad(&e)
            });
        }
        files.push((rel, Data::File(to)));
    }
    drop(a);
    ModBundle::of_watched(files, cancelled)
}

/// The sources' file, the listings beside it.
#[derive(Debug, Clone)]
pub struct Place {
    /// `<cache>/mods`.
    pub root: PathBuf,
}

impl Place {
    /// Under the builder's cache folder.
    #[must_use]
    pub fn new(cache: &Path) -> Self {
        Self { root: cache.join("mods") }
    }

    fn file(&self) -> PathBuf {
        self.root.join("sources.json")
    }

    /// A source's own folder: its listing.
    #[must_use]
    pub fn dir_of(&self, s: &Source) -> PathBuf {
        let key = format!("{}\n{}", s.url, s.path.as_deref().unwrap_or(""));
        let hex = mods_stamp::hex(&mods_stamp::sha256(key.as_bytes()));
        self.root.join("sources").join(&hex[..16])
    }

    /// A scratch folder for a fetch.
    #[must_use]
    pub fn scratch(&self) -> PathBuf {
        build_core::fsx::temporary(&self.root.join("tmp").join("fetch"))
    }

    fn defaults_file(&self) -> PathBuf {
        self.root.join("defaults.json")
    }

    /// The sources, in the player's order (none when the file is not there yet), with each default repo never added
    /// before at the end, not fetched yet.
    pub fn read(&self) -> Result<SourcesFile, OpError> {
        let mut f = match std::fs::read(self.file()) {
            Ok(b) => {
                let f: SourcesFile = serde_json::from_slice(&b)
                    .map_err(|e| OpError::new("failed", format!("{}: {e}", self.file().display())))?;
                if f.v != 1 {
                    return Err(OpError::new("failed", format!("{}: format {}, not 1", self.file().display(), f.v)));
                }
                f
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => SourcesFile { v: 1, sources: Vec::new() },
            Err(e) => return Err(OpError::new("failed", format!("{}: {e}", self.file().display()))),
        };
        // (a default repo at a former URL: moved, fetched again there; the same source twice after, kept once, first)
        for s in &mut f.sources {
            let now = moved(&s.url, s.path.as_deref());
            if now != s.url {
                let old = self.dir_of(s);
                s.url = now;
                s.fetched = None;
                s.error = None;
                // (its last verified listing comes along, the same key's: it is what it offers until the new address
                // answers, offline or if the first fetch there fails, and what `mod update` finds first)
                self.carry_listing(&old, &self.dir_of(s));
            }
        }
        let mut seen = std::collections::BTreeSet::new();
        f.sources.retain(|s| seen.insert((s.url.clone(), s.path.clone())));
        let added = self.defaults_added()?;
        for d in defaults() {
            if added.iter().any(|u| u == d.url) || f.sources.iter().any(|s| s.url == d.url && s.path.is_none()) {
                continue;
            }
            f.sources.push(Source {
                url: d.url.to_owned(),
                path: None,
                kind: Kind::Repo,
                name: d.name.to_owned(),
                key: Some(d.key.to_owned()),
                follow_branch: false,
                fetched: None,
                error: None,
            });
        }
        Ok(f)
    }

    /// A moved source's cached files (its listing) copied to its new folder, when that has no listing yet. The
    /// listing goes last and whole (written to a temporary name, then linked in), so an interrupted copy leaves none
    /// there and the next read copies again, and a listing another builder wrote there meanwhile is never replaced.
    fn carry_listing(&self, from: &Path, to: &Path) {
        if to.join(LISTING).exists() {
            return;
        }
        let Ok(listing) = std::fs::read(from.join(LISTING)) else { return };
        let Ok(entries) = std::fs::read_dir(from) else { return };
        if std::fs::create_dir_all(to).is_err() {
            return;
        }
        for e in entries.flatten() {
            if e.file_name() != LISTING && e.file_name() != LEGACY_LISTING && e.file_type().is_ok_and(|t| t.is_file()) {
                let _ = std::fs::copy(e.path(), to.join(e.file_name()));
            }
        }
        // (never over a listing another builder has written meanwhile, a fresher one from the new address: written
        // under a temporary name, then linked in, which fails if one is there already)
        let tmp = build_core::fsx::temporary(&to.join(LISTING));
        // (on a drive without hard links nothing is carried: the source is fetched again at its new address, as a
        // rename could replace a listing written meanwhile)
        if std::fs::write(&tmp, &listing).is_ok() {
            let _ = std::fs::hard_link(&tmp, to.join(LISTING));
        }
        let _ = std::fs::remove_file(&tmp);
    }

    /// The default repos added already, each by its URL now (a former URL moved), once.
    fn defaults_added(&self) -> Result<Vec<String>, OpError> {
        let mut added = self.defaults_recorded()?;
        for u in &mut added {
            *u = moved(u, None);
        }
        let mut seen = std::collections::BTreeSet::new();
        added.retain(|u| seen.insert(u.clone()));
        Ok(added)
    }

    /// `defaults.json`'s URLs as written.
    fn defaults_recorded(&self) -> Result<Vec<String>, OpError> {
        let file = self.defaults_file();
        match std::fs::read(&file) {
            Ok(b) => {
                serde_json::from_slice::<DefaultsFile>(&b).ok().filter(|d| d.v == 1).map(|d| d.added).ok_or_else(|| {
                    OpError::new("failed", format!("{}: not a defaults file of format 1", file.display()))
                })
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Vec::new()),
            Err(e) => Err(OpError::new("failed", format!("{}: {e}", file.display()))),
        }
    }

    /// The sources written whole, and every default repo remembered as added (by its URL now): [`Self::read`] added
    /// the ones it lacked, so a default the player removes after stays removed.
    pub fn write(&self, f: &SourcesFile) -> Result<(), OpError> {
        let mut text = serde_json::to_vec_pretty(f).map_err(|e| OpError::new("failed", e.to_string()))?;
        text.push(b'\n');
        build_core::fsx::write_atomic(&self.file(), &text).map_err(|e| OpError::new("failed", e.to_string()))?;
        // (as recorded, a former URL kept: a builder from before the move, run again, still finds the repo added, and
        // a removed one stays removed for it too)
        // (and every default repo by its URL now as well, written out, not only through a former one)
        let recorded = self.defaults_recorded()?;
        let mut added = recorded.clone();
        for d in defaults() {
            if !added.iter().any(|u| u == d.url) {
                added.push(d.url.to_owned());
            }
        }
        if added == recorded {
            return Ok(());
        }
        let mut text = serde_json::to_vec_pretty(&DefaultsFile { v: 1, added })
            .map_err(|e| OpError::new("failed", e.to_string()))?;
        text.push(b'\n');
        build_core::fsx::write_atomic(&self.defaults_file(), &text).map_err(|e| OpError::new("failed", e.to_string()))
    }

    /// A source's last listing (an empty one when it has none).
    #[must_use]
    pub fn listing(&self, s: &Source) -> Listing {
        let read = |dir: PathBuf| -> Option<Listing> {
            let file = |name: &str| std::fs::read(dir.join(name)).ok().and_then(|b| serde_json::from_slice(&b).ok());
            // (an older builder's: its mods until the next fetch, which reads its tags and its `.lsmod` again)
            file(LISTING).or_else(|| {
                file(LEGACY_LISTING).map(|l: Listing| Listing { commits: BTreeMap::new(), content: None, ..l })
            })
        };
        if let Some(l) = read(self.dir_of(s)) {
            return l;
        }
        // (a default repo that moved, its listing not carried to its new folder yet (a drive without hard links): the
        // one last verified at a former URL, until its new address answers)
        if s.path.is_none()
            && let Some(d) = defaults().into_iter().find(|d| d.url == s.url)
        {
            for former in d.former {
                let at = Source { url: (*former).to_owned(), ..s.clone() };
                if let Some(l) = read(self.dir_of(&at)) {
                    return l;
                }
            }
        }
        Listing::default()
    }

    /// A source's listing written; and, when the source has none for the older builders (one this builder added),
    /// one they read: its releases without what they need, never over one they wrote.
    pub fn write_listing(&self, s: &Source, l: &Listing) -> Result<(), OpError> {
        let dir = self.dir_of(s);
        let failed = |e: String| OpError::new("failed", e);
        let text = serde_json::to_vec(l).map_err(|e| failed(e.to_string()))?;
        build_core::fsx::write_atomic(&dir.join(LISTING), &text).map_err(|e| failed(e.to_string()))?;
        if !dir.join(LEGACY_LISTING).exists() {
            let mut older = serde_json::to_value(l).map_err(|e| failed(e.to_string()))?;
            let mut releases: Vec<&mut serde_json::Value> = Vec::new();
            if let Some(o) = older.as_object_mut() {
                for (k, v) in o.iter_mut() {
                    match (k.as_str(), v) {
                        ("mods", serde_json::Value::Array(mods)) => releases
                            .extend(mods.iter_mut().flat_map(|m| m["releases"].as_array_mut().into_iter().flatten())),
                        ("commits", serde_json::Value::Object(c)) => releases.extend(c.values_mut()),
                        _ => (),
                    }
                }
            }
            for r in releases.into_iter().filter_map(serde_json::Value::as_object_mut) {
                r.remove("requires");
                r.remove("game_builds");
            }
            // (written under a temporary name, then linked in: one an older builder wrote meanwhile stays; on a drive
            // without hard links, made only where there is none, then written)
            let to = dir.join(LEGACY_LISTING);
            let tmp = build_core::fsx::temporary(&to);
            let older = serde_json::to_vec(&older).map_err(|e| failed(e.to_string()))?;
            let linked = std::fs::write(&tmp, &older).and_then(|()| std::fs::hard_link(&tmp, &to));
            let _ = std::fs::remove_file(&tmp);
            if let Err(e) = linked
                && e.kind() != std::io::ErrorKind::AlreadyExists
            {
                use std::io::Write as _;
                if let Ok(mut f) = std::fs::OpenOptions::new().write(true).create_new(true).open(&to)
                    && f.write_all(&older).is_err()
                {
                    // (a part written is no listing: the older builder fetches the source again)
                    let _ = std::fs::remove_file(&to);
                }
            }
        }
        Ok(())
    }
}

/// Now, as RFC 3339 in UTC (`2026-11-24T10:00:00Z`).
#[must_use]
pub fn now() -> String {
    let secs = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs());
    rfc3339(secs)
}

/// Seconds since 1970 as RFC 3339 in UTC.
#[must_use]
pub fn rfc3339(secs: u64) -> String {
    let days = secs / 86_400;
    let rem = secs % 86_400;
    // (the civil date of a day count: Howard Hinnant's days_from_civil, inverted)
    let z = days + 719_468;
    let era = z / 146_097;
    let doe = z % 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + u64::from(m <= 2);
    format!("{y:04}-{m:02}-{d:02}T{:02}:{:02}:{:02}Z", rem / 3600, rem % 3600 / 60, rem % 60)
}

/// One mod as the sources offer it: from the first source (by the player's order) that has it, with the other
/// sources that have it too.
#[derive(Debug, Clone)]
pub struct Offered {
    /// The source used.
    pub source: Source,
    /// The mod as that source lists it.
    pub m: RepoMod,
    /// The other sources that list the same id (not used while this one has it).
    pub clash: Vec<String>,
}

/// Every mod the sources offer, each once (the player's order decides; the clash is kept), in the sources' order.
#[must_use]
pub fn offered(place: &Place, sources: &[Source]) -> Vec<Offered> {
    let mut out: Vec<Offered> = Vec::new();
    for s in sources {
        for m in place.listing(s).mods {
            match out.iter_mut().find(|o| o.m.id == m.id) {
                Some(o) => o.clash.push(s.spec()),
                None => out.push(Offered { source: s.clone(), m, clash: Vec::new() }),
            }
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn each_kind_of_url() {
        let g = |u: &str, p: Option<&str>| origin(u, p).unwrap();
        assert_eq!(g("https://h/o/r.git", None), Origin::Git { url: "https://h/o/r.git".into(), path: None });
        assert_eq!(g("https://h/o/r/", None), Origin::Git { url: "https://h/o/r".into(), path: None });
        assert_eq!(g("git@h:o/r.git", None), Origin::Git { url: "git@h:o/r.git".into(), path: None });
        assert_eq!(
            g("https://h/o/r?path=mods/hud", None),
            Origin::Git { url: "https://h/o/r".into(), path: Some("mods/hud".into()) }
        );
        assert_eq!(
            g("https://h/o/r", Some("/a/")),
            Origin::Git { url: "https://h/o/r".into(), path: Some("a".into()) }
        );
        assert_eq!(
            g("https://site/x/longshot-repo.json", None),
            Origin::RepoFile("https://site/x/longshot-repo.json".into())
        );
        assert_eq!(g("https://site/hud-1.0.0.lsmod", None), Origin::Package("https://site/hud-1.0.0.lsmod".into()));
        assert!(origin("http://h/o/r.git", None).is_err());
        assert!(origin("file:///x", None).is_err());
        assert!(origin("https://h/o/r?path=../x", None).is_err());
        assert!(origin("https://h/o/r?path=a", Some("b")).is_err());
    }

    #[test]
    fn an_older_builders_listing_is_read_until_the_next_fetch_and_never_written() {
        let dir = crate::testing::Scratch::new("sources-legacy-listing");
        let place = Place { root: dir.path().to_path_buf() };
        let s = Source {
            url: "https://h/o/r".into(),
            path: None,
            kind: Kind::Mod,
            name: "r".into(),
            key: None,
            follow_branch: false,
            fetched: None,
            error: None,
        };
        let at = place.dir_of(&s);
        std::fs::create_dir_all(&at).unwrap();
        let old = r#"{"mods":[{"id":"a/b","releases":[]}],"commits":{"abc":{"version":"1.0.0","api":0,"sha256":"x","size":1}},"content":"h"}"#;
        std::fs::write(at.join(LEGACY_LISTING), old).unwrap();
        let l = place.listing(&s);
        assert_eq!(l.mods.len(), 1, "its mods, until the next fetch");
        assert!(l.commits.is_empty() && l.content.is_none(), "its tags and its .lsmod read again by that fetch");
        place.write_listing(&s, &Listing::default()).unwrap();
        assert_eq!(
            std::fs::read_to_string(at.join(LEGACY_LISTING)).unwrap(),
            old,
            "the older builder's own, untouched"
        );
        assert!(place.listing(&s).mods.is_empty(), "this builder's own, once written");
    }

    #[test]
    fn a_source_this_builder_added_has_a_listing_older_builders_read() {
        let dir = crate::testing::Scratch::new("sources-seeded-listing");
        let place = Place { root: dir.path().to_path_buf() };
        let s = Source {
            url: "https://h/o/new".into(),
            path: None,
            kind: Kind::Mod,
            name: "new".into(),
            key: None,
            follow_branch: false,
            fetched: None,
            error: None,
        };
        let needs = Release {
            version: "1.0.0".into(),
            requires: vec!["player.state.life".into()],
            game_builds: vec!["e0f3ccfa".into()],
            ..Release::default()
        };
        let l = Listing {
            mods: vec![RepoMod { id: "a/b".into(), releases: vec![needs.clone()], ..RepoMod::default() }],
            commits: [("abc".to_owned(), needs)].into_iter().collect(),
            content: None,
        };
        place.write_listing(&s, &l).unwrap();
        let older = std::fs::read_to_string(place.dir_of(&s).join(LEGACY_LISTING)).unwrap();
        assert!(older.contains("a/b") && !older.contains("requires") && !older.contains("game_builds"), "{older}");
        assert_eq!(place.listing(&s), l, "this builder reads its own, with what each release needs");
    }

    #[test]
    fn a_mod_of_the_older_format_is_told_so() {
        let files =
            |names: &[&str]| names.iter().map(|n| ((*n).to_owned(), Data::Bytes(b"{}".to_vec()))).collect::<Vec<_>>();
        let e = ModBundle::of(files(&["mod.json", "src/main.ts"])).expect_err("refused");
        assert_eq!(e.text, api::manifest::file::OLD_FORMAT);
        let e = ModBundle::of(files(&["src/main.ts"])).expect_err("refused");
        assert!(e.text.contains("no mod.toml at the mod's root"), "{}", e.text);
    }

    #[test]
    fn a_refused_package_leaves_no_scratch_folder() {
        let tmp = crate::testing::Scratch::new("package-refused");
        let net = crate::net::FakeNet::default();
        let url = "https://h/huge-1.0.0.lsmod";
        net.serve_sized(url, 0, Some(DOWNLOAD_MAX + 1));
        let watch = Watch::none();
        let scratch = tmp.path().join("fetch");
        let fetcher = Fetcher { net: &net, scratch: scratch.clone(), watch: &watch };
        let e = fetcher.fetch(&Origin::Package(url.into()), None, false, None).expect_err("refused");
        assert_eq!(e.code, "network", "{}", e.text);
        assert!(!scratch.exists(), "the scratch folder is left: {}", scratch.display());
    }

    #[test]
    fn times() {
        assert_eq!(rfc3339(0), "1970-01-01T00:00:00Z");
        assert_eq!(rfc3339(1_795_000_000), "2026-11-18T11:06:40Z");
        assert_eq!(rfc3339(951_782_400), "2000-02-29T00:00:00Z");
    }
}
