//! A mod repo's index, `longshot-repo.json` v1, and its signature, `longshot-repo.json.sig` (the modding spec's
//! chapter 15).
//!
//! ```json
//! {"v": 1, "name": "…", "key": "<Ed25519 public key, base64>",
//!  "mods": [{"id": "owner/name", "name": "…", "summary": "…", "description": "…", "source_code": "https://…",
//!            "tags": ["…"], "icon": "https://…",
//!            "screenshots": ["https://…"], "updated": "2026-11-24T10:00:00Z",
//!            "releases": [
//!    {"version": "1.2.0", "api": 55, "sha256": "<the mod's content hash>", "size": 12345, "permissions": [...],
//!     "git": {"url": "https://…", "commit": "<full id>", "path": "sub/dir"},
//!     "files": [{"url": "https://…/x.lsmod"}, {"url": "https://mirror/x.lsmod"}]}]}]}
//! ```
//!
//! A release may also say what it needs of the Longshot it runs on beyond `api` and `dependencies`' `longshot >= ...`:
//! `"requires": ["player.state.life"]` (its `mod.toml`'s `requires`) and `"game_builds": ["<build id>"]` (its
//! `game.builds`; left out for every build), and that it is a beta, `"prerelease": true`. An installer picks the newest
//! release that passes the loader's own check of these ([`crate::compat`]).
//!
//! Read tolerantly where it can grow: a key this reader does not know is ignored, so an index that gains a field stays
//! readable by the builders already shipped (a change they must not misread is a new `v`). Refused: a `v` other than 1,
//! a release with neither `git` nor `files`, a URL that is not HTTPS (git's also `ssh://` and `user@host:path`), a hash that is not 64
//! lowercase hex digits, an id, a version, a feature's name or a build id the manifest reader would refuse, and an id or
//! a version twice. A mod's
//! `name`, `summary`, `description`, `source_code`, `tags`, `icon`, `screenshots` and `updated` are optional: what a list of mods shows before one
//! is installed.
//!
//! `sha256` is our content hash over the mod's shipped files ([`crate::hash`]), never git's SHA-1 or a package's
//! bytes: where the bytes came from does not matter, and what is checked is what is trusted.
//!
//! The signature file is the Ed25519 signature of the index's bytes exactly as served, in base64 (spaces and line
//! ends around it are ignored), verified with the key the player accepted when the repo was added, never with the key
//! the file names: that key must be the accepted one ([`check_key`]).

use base64::Engine as _;
use serde::{Deserialize, Serialize};

/// The index's name at a repo's root (or its URL's last part).
pub const INDEX: &str = "longshot-repo.json";
/// Its signature's name beside it.
pub const SIG: &str = "longshot-repo.json.sig";
/// The most bytes an index may have.
pub const INDEX_MAX: u64 = 16 << 20;
/// The most bytes a signature file may have.
pub const SIG_MAX: u64 = 1024;
/// The most mods an index lists.
pub const MODS_MAX: usize = 20_000;
/// The most dependencies a release lists.
pub const DEPENDENCIES_MAX: usize = 64;
/// The most releases a mod lists.
pub const RELEASES_MAX: usize = 1_000;
/// The most entries a release's `requires` or `game_builds` has.
pub const LIST_MAX: usize = 256;

/// A repo Longshot adds for every player ([`crate::sources::Place::read`] adds it once), its key built in.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DefaultRepo {
    /// Its URL, as a source's.
    pub url: &'static str,
    /// Its name until its index is first fetched.
    pub name: &'static str,
    /// Its Ed25519 public key (base64): the only key accepted for it, never asked for.
    pub key: &'static str,
    /// The URLs it had before: a source of one of them is this repo, moved to `url` when the sources are read
    /// ([`crate::sources::Place::read`]), its key and its removal kept.
    pub former: &'static [&'static str],
}

/// The default repos: MagicBeanDev's own, `MagicBeanDev/LongshotMods` (its private key is the maintainers'). Its index
/// is published as the repository's `index-<N>` releases by MagicBeanAdmin/Release and read from the release mirror,
/// releases.magicbean.dev; the mods submitted to it are on `main`, where the index was before.
pub const DEFAULT_REPOS: &[DefaultRepo] = &[DefaultRepo {
    url: "https://releases.magicbean.dev/MagicBeanDev/LongshotMods/longshot-repo.json",
    name: "Longshot mods",
    key: "/2K8LBF+S7sVughrFqXczP4V4mjrL0HWrbEm++dKliU=",
    former: &["https://git.magicbean.dev/MagicBeanDev/LongshotMods/raw/branch/main/longshot-repo.json"],
}];

/// A repo's index.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct RepoFile {
    /// The format: 1.
    pub v: u32,
    /// The repo's name as a player sees it.
    pub name: String,
    /// Its Ed25519 public key, base64.
    pub key: String,
    /// Its mods.
    pub mods: Vec<RepoMod>,
}

/// One mod a repo offers.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct RepoMod {
    /// `owner/name`.
    pub id: String,
    /// Its name as shown (its id when not given).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    /// A line saying what it is.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub summary: Option<String>,
    /// What it does, a sentence or two: its manifest's `description` (at most 1024 bytes).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub description: Option<String>,
    /// Where its source can be read, an https:// web page: its manifest's `sourceCode`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub source_code: Option<String>,
    /// Words it is found by.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub tags: Vec<String>,
    /// What kind of mod it is (`ui`, `gameplay`, `graphics`...), the repo's own words beside its tags.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub categories: Vec<String>,
    /// Its icon's URL (HTTPS).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub icon: Option<String>,
    /// Its screenshots' URLs (HTTPS).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub screenshots: Vec<String>,
    /// When it last changed (RFC 3339).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub updated: Option<String>,
    /// Its releases.
    pub releases: Vec<Release>,
}

/// One release of a mod: where its files are, and their content hash.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct Release {
    /// Its version, `1.2.0`.
    pub version: String,
    /// The API version it was written for: its major number (`mod.toml`'s `"api": "0.1"` is 0).
    pub api: u32,
    /// The API version's minor number, when the release says it (a 0.x API's minor decides what fits).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub api_minor: Option<u32>,
    /// Our content hash of its shipped files.
    pub sha256: String,
    /// Its files' bytes together.
    pub size: u64,
    /// The permissions it asks for.
    #[serde(default)]
    pub permissions: Vec<String>,
    /// Its files at a git commit.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub git: Option<GitPin>,
    /// Its files as packages (`.lsmod`), each URL holding the same files (mirrors).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub files: Vec<FileRef>,
    /// A beta: offered only to a player who asked for this mod's betas ([`crate::compat::Betas`]), never as a
    /// dependency; or a single mod's newest commit when the player follows the branch.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub prerelease: bool,
    /// The API features it cannot run without: its `mod.toml`'s `requires`.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub requires: Vec<String>,
    /// The first nightly it loads on: its `mod.toml`'s `minNightly`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub min_nightly: Option<u32>,
    /// The game builds it is for: its `mod.toml`'s `game.builds` (empty, or `["*"]`, for every build).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub game_builds: Vec<String>,
    /// The mods it needs, as its `mod.toml`'s `dependencies` writes them (`owner/name>=1.2.0`, `?owner/name`...):
    /// `install` fetches the required ones it can (`install --plan` lists them first).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub dependencies: Vec<String>,
    /// Its licence (an SPDX expression, as its `mod.toml`'s `license`).
    #[serde(default, alias = "license", skip_serializing_if = "Option::is_none")]
    pub licence: Option<String>,
    /// Taken back by its source (a bad release): never offered as the newest, an update or a dependency, and not
    /// installed unless named by its version.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub withdrawn: bool,
    /// It replaces game files (it ships whole files in `romfs/` or `romfslite/`, not only asset patches:
    /// `tier::replaces_game_file`): shown beside its tier. A repository's index gives it as it is (`false` when left
    /// out); a single-mod source's is worked out from its files.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub replaces_game_files: bool,
}

/// A release's files at a git commit.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct GitPin {
    /// The repository.
    pub url: String,
    /// The commit's full id.
    pub commit: String,
    /// The mod's folder in it (its root when not given).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub path: Option<String>,
}

/// A package of a release's files.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct FileRef {
    /// Its URL (HTTPS).
    pub url: String,
}

/// Why an index or its signature is refused.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum RepoError {
    /// Not an index this reader takes.
    #[error("{INDEX}: {0}")]
    Bad(String),
    /// The signature does not verify, or is not one.
    #[error("{SIG}: {0}")]
    Signature(String),
    /// The index names another key than the one accepted.
    #[error("the repo's key changed (it was {accepted}, it is now {found}): not used until you accept the new key")]
    KeyChanged {
        /// The key accepted.
        accepted: String,
        /// The key the index names.
        found: String,
    },
}

/// Whether `s` is a content hash: 64 lowercase hex digits.
#[must_use]
pub fn hash_ok(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'))
}

/// Whether `s` is a git commit's full id (SHA-1's 40 or SHA-256's 64 hex digits).
#[must_use]
pub fn commit_ok(s: &str) -> bool {
    (s.len() == 40 || s.len() == 64) && s.bytes().all(|c| c.is_ascii_hexdigit())
}

/// Whether `p` is a folder inside a repository: relative, `/`-separated, no `.` or `..`.
#[must_use]
pub fn sub_path_ok(p: &str) -> bool {
    build_base::fsx::relative_ok(p)
}

/// Whether `v` is a mod's version as `mod.toml` has it.
#[must_use]
pub fn version_ok(v: &str) -> bool {
    api::manifest::Version::parse(v, false).is_some()
}

/// An index's bytes read and checked (not its signature: [`verify`]).
pub fn parse(bytes: &[u8]) -> Result<RepoFile, RepoError> {
    if bytes.len() as u64 > INDEX_MAX {
        return Err(RepoError::Bad(format!("larger than {INDEX_MAX} bytes")));
    }
    let mut file: RepoFile = serde_json::from_slice(bytes).map_err(|e| RepoError::Bad(e.to_string()))?;
    // (a description's \r\n is one line break, as the manifest's: its 1024 bytes are counted once it is)
    for d in file.mods.iter_mut().filter_map(|m| m.description.as_mut()).filter(|d| d.contains("\r\n")) {
        *d = d.replace("\r\n", "\n");
    }
    if file.v != 1 {
        return Err(RepoError::Bad(format!("format {} (this builder reads 1: update it)", file.v)));
    }
    key_bytes(&file.key).map_err(RepoError::Bad)?;
    if file.mods.len() > MODS_MAX {
        return Err(RepoError::Bad(format!("more than {MODS_MAX} mods")));
    }
    let mut ids = std::collections::BTreeSet::new();
    for m in &file.mods {
        check_mod(m).map_err(|e| RepoError::Bad(format!("{}: {e}", m.id)))?;
        if !ids.insert(m.id.as_str()) {
            return Err(RepoError::Bad(format!("{} twice", m.id)));
        }
    }
    Ok(file)
}

fn check_mod(m: &RepoMod) -> Result<(), String> {
    if !api::manifest::id_valid(&m.id) {
        return Err("not a mod's id (owner/name)".into());
    }
    for u in m.icon.iter().chain(&m.screenshots) {
        if !crate::net::https_ok(u) {
            return Err(format!("{u}: not an https:// URL"));
        }
    }
    if let Some(u) = m.source_code.as_deref().filter(|u| !api::manifest::source_url_ok(u)) {
        return Err(format!("source_code {u}: not an https:// URL"));
    }
    // (its line breaks are the manifest's: builders before them refuse the whole index for one, publishing.md)
    if m.description
        .as_deref()
        .is_some_and(|d| d.is_empty() || d.len() > 1024 || d.chars().any(|c| c.is_control() && c != '\n'))
    {
        return Err(
            "description: empty, longer than 1024 bytes, or with a control character other than a line break".into()
        );
    }
    if m.releases.len() > RELEASES_MAX {
        return Err(format!("more than {RELEASES_MAX} releases"));
    }
    let mut seen = std::collections::BTreeSet::new();
    for r in &m.releases {
        check_release(r).map_err(|e| format!("{}: {e}", r.version))?;
        if !seen.insert(r.version.as_str()) {
            return Err(format!("{} twice", r.version));
        }
    }
    Ok(())
}

/// A release's own rules (an index's, and the ones a single mod's source makes).
pub fn check_release(r: &Release) -> Result<(), String> {
    // (a followed commit's release is listed as `1.2.0-<commit>` when a tag has `1.2.0` already)
    let base = match r.version.split_once('-') {
        Some((v, c))
            if r.git.is_some() && r.prerelease && !c.is_empty() && c.bytes().all(|b| b.is_ascii_hexdigit()) =>
        {
            v
        }
        _ => r.version.as_str(),
    };
    if !version_ok(base) {
        return Err("not a version (1.2.0)".into());
    }
    if !hash_ok(&r.sha256) {
        return Err("sha256 is not 64 lowercase hex digits".into());
    }
    if r.git.is_none() && r.files.is_empty() {
        return Err("neither git nor files".into());
    }
    if let Some(g) = &r.git {
        if !crate::net::git_url_ok(&g.url) {
            return Err(format!("{}: not a git URL", g.url));
        }
        if !commit_ok(&g.commit) {
            return Err(format!("{}: not a commit's full id", g.commit));
        }
        if g.path.as_deref().is_some_and(|p| !sub_path_ok(p)) {
            return Err("git.path is not a folder inside the repository".into());
        }
    }
    if r.dependencies.len() > DEPENDENCIES_MAX {
        return Err(format!("more than {DEPENDENCIES_MAX} dependencies"));
    }
    if let Some(e) = r.dependencies.iter().find_map(|d| api::manifest::Dep::parse(d).err()) {
        return Err(format!("dependencies: {e}"));
    }
    if let Some(f) = r.files.iter().find(|f| !crate::net::https_ok(&f.url)) {
        return Err(format!("{}: not an https:// URL", f.url));
    }
    if r.requires.len() > LIST_MAX || r.game_builds.len() > LIST_MAX {
        return Err(format!("more than {LIST_MAX} requires or game_builds"));
    }
    if let Some(q) = r.requires.iter().find(|q| !api::manifest::feature_ok(q)) {
        return Err(format!("requires: \"{q}\" is not an API feature's name"));
    }
    if r.min_nightly == Some(0) {
        return Err("min_nightly: 0 is not a nightly's number".into());
    }
    if let Some(b) = r.game_builds.iter().find(|b| !api::manifest::build_ok(b)) {
        return Err(format!("game_builds: \"{b}\" is not a game build id"));
    }
    if r.game_builds.len() > 1 && r.game_builds.iter().any(|b| b == "*") {
        return Err("game_builds: \"*\" with build ids".into());
    }
    // (as a manifest's lists: a value twice is refused, so an index never says what no manifest could)
    for (name, list) in [("requires", &r.requires), ("game_builds", &r.game_builds)] {
        let mut seen = std::collections::BTreeSet::new();
        if let Some(twice) = list.iter().find(|v| !seen.insert(v.as_str())) {
            return Err(format!("{name}: \"{twice}\" is listed twice"));
        }
    }
    Ok(())
}

/// A key's 32 bytes from its base64.
fn key_bytes(key: &str) -> Result<[u8; 32], String> {
    let raw = base64::engine::general_purpose::STANDARD
        .decode(key.trim())
        .map_err(|e| format!("the key is not base64 ({e})"))?;
    raw.try_into().map_err(|_| "the key is not 32 bytes (an Ed25519 public key)".to_owned())
}

/// Whether `key` is an Ed25519 public key in base64.
#[must_use]
pub fn key_ok(key: &str) -> bool {
    key_bytes(key).is_ok_and(|k| ed25519_dalek::VerifyingKey::from_bytes(&k).is_ok())
}

/// The index's key against the one accepted for the repo: refused when they differ.
pub fn check_key(file: &RepoFile, accepted: &str) -> Result<(), RepoError> {
    if file.key.trim() == accepted.trim() {
        Ok(())
    } else {
        Err(RepoError::KeyChanged { accepted: accepted.into(), found: file.key.clone() })
    }
}

/// The signature file `sig` over the index's `bytes`, verified with `key` (base64): strictly (no weak keys, no
/// malleable signatures).
pub fn verify(bytes: &[u8], sig: &[u8], key: &str) -> Result<(), RepoError> {
    let key = key_bytes(key).map_err(RepoError::Signature)?;
    let key =
        ed25519_dalek::VerifyingKey::from_bytes(&key).map_err(|e| RepoError::Signature(format!("the key: {e}")))?;
    let text = std::str::from_utf8(sig).map_err(|_| RepoError::Signature("not base64 text".into()))?;
    let raw = base64::engine::general_purpose::STANDARD
        .decode(text.trim())
        .map_err(|e| RepoError::Signature(format!("not base64 ({e})")))?;
    let raw: [u8; 64] = raw.try_into().map_err(|_| RepoError::Signature("not 64 bytes".into()))?;
    key.verify_strict(bytes, &ed25519_dalek::Signature::from_bytes(&raw))
        .map_err(|_| RepoError::Signature("the signature does not match the index and the repo's key".into()))
}

/// Whether a release fits this game's API (`api::bindings::API_VERSION`), by the loader's rule: the same major, and
/// a minor no newer (for a 0.x API, the same minor). `None` when it cannot be told: a 0.x API and a release that
/// gives no minor.
#[must_use]
pub fn fits(r: &Release) -> Option<bool> {
    let (major, minor) = (u32::from(api::bindings::API_VERSION_MAJOR), u32::from(api::bindings::API_VERSION_MINOR));
    if r.api != major {
        return Some(false);
    }
    match (major, r.api_minor) {
        (0, None) => None,
        (0, Some(m)) => Some(m == minor),
        (_, m) => Some(m.is_none_or(|m| m <= minor)),
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// A key pair for tests: (the signing key, its public key in base64).
    pub(crate) fn keys(seed: u8) -> (ed25519_dalek::SigningKey, String) {
        let sk = ed25519_dalek::SigningKey::from_bytes(&[seed; 32]);
        let pk = base64::engine::general_purpose::STANDARD.encode(sk.verifying_key().to_bytes());
        (sk, pk)
    }

    /// `bytes` signed, as a `.sig` file holds it.
    pub(crate) fn sign(sk: &ed25519_dalek::SigningKey, bytes: &[u8]) -> Vec<u8> {
        use ed25519_dalek::Signer as _;
        format!("{}\n", base64::engine::general_purpose::STANDARD.encode(sk.sign(bytes).to_bytes())).into_bytes()
    }

    pub(crate) fn index(key: &str, extra: &str) -> String {
        format!(
            r#"{{"v": 1, "name": "Test mods", "key": "{key}", "mods": [{{"id": "a/hud", "name": "HUD", "releases": [
              {{"version": "1.2.0", "api": 55, "sha256": "{h}", "size": 10, "permissions": ["ui"]{extra},
               "files": [{{"url": "https://example.org/hud.lsmod"}}]}}]}}]}}"#,
            h = "0".repeat(64)
        )
    }

    #[test]
    fn a_good_index_and_its_signature() {
        let (sk, pk) = keys(1);
        let text = index(&pk, "");
        let file = parse(text.as_bytes()).unwrap();
        assert_eq!(file.mods[0].releases[0].permissions, ["ui"]);
        verify(text.as_bytes(), &sign(&sk, text.as_bytes()), &pk).unwrap();
        check_key(&file, &pk).unwrap();
        assert!(key_ok(&pk));
    }

    #[test]
    fn unknown_fields_are_ignored_so_an_index_can_grow() {
        let (_, pk) = keys(1);
        let release = parse(index(&pk, r#", "extra": 1, "later": {"x": [1]}"#).as_bytes()).unwrap();
        assert_eq!(release.mods[0].releases[0].version, "1.2.0");
        let top = index(&pk, "").replacen(r#""v": 1"#, r#""v": 1, "more": true"#, 1);
        assert!(parse(top.as_bytes()).is_ok());
        let in_mod = index(&pk, "").replacen(r#""name": "HUD","#, r#""name": "HUD", "stars": 5,"#, 1);
        assert!(parse(in_mod.as_bytes()).is_ok());
        let git = r#", "git": {"url": "https://g.example/a.git", "commit": "COMMIT", "branch": "main"}"#
            .replace("COMMIT", &"a".repeat(40));
        assert!(parse(index(&pk, &git).as_bytes()).is_ok());
        assert!(parse(index(&pk, "").replacen(r#""v": 1"#, r#""v": 2"#, 1).as_bytes()).is_err(), "a new format");
    }

    #[test]
    fn a_release_says_its_needs_and_that_it_is_a_beta() {
        let (_, pk) = keys(1);
        let text = index(
            &pk,
            r#", "prerelease": true, "requires": ["player.state.life"], "game_builds": ["e0f3ccfa"], "min_nightly": 1748"#,
        );
        let r = &parse(text.as_bytes()).unwrap().mods[0].releases[0];
        assert!(r.prerelease);
        assert_eq!(r.min_nightly, Some(1748));
        assert_eq!(
            (r.requires.as_slice(), r.game_builds.as_slice()),
            (&["player.state.life".to_owned()][..], &["e0f3ccfa".to_owned()][..])
        );
        // (written back only when said: an index without them is the same bytes as before)
        let plain = serde_json::to_value(&parse(index(&pk, "").as_bytes()).unwrap().mods[0].releases[0]).unwrap();
        assert!(
            plain.get("min_nightly").is_none()
                && plain.get("requires").is_none()
                && plain.get("game_builds").is_none()
                && plain.get("prerelease").is_none()
        );
        for bad in [
            r#", "min_nightly": 0"#,
            r#", "min_nightly": "1748""#,
            r#", "requires": ["Player"]"#,
            r#", "requires": [""]"#,
            r#", "game_builds": ["E0F3CCFA"]"#,
            r#", "game_builds": ["abc"]"#,
            r#", "game_builds": ["*", "e0f3ccfa"]"#,
            r#", "game_builds": ["e0f3ccfa", "e0f3ccfa"]"#,
            r#", "requires": ["player.state.life", "player.state.life"]"#,
        ] {
            assert!(parse(index(&pk, bad).as_bytes()).is_err(), "{bad}");
        }
    }

    #[test]
    fn bad_values_are_refused() {
        let (_, pk) = keys(1);
        assert!(parse(index("bm90IGEga2V5", "").as_bytes()).is_err());
        let http = index(&pk, "").replace("https://example.org", "http://example.org");
        assert!(parse(http.as_bytes()).is_err());
        let no_source =
            index(&pk, "").replace(r#""files": [{"url": "https://example.org/hud.lsmod"}]"#, r#""files": []"#);
        assert!(parse(no_source.as_bytes()).unwrap_err().to_string().contains("neither git nor files"));
        let git = index(&pk, r#", "git": {"url": "https://g.example/a.git", "commit": "abc"}"#);
        assert!(parse(git.as_bytes()).is_err(), "a commit's full id only");
        let up = index(&pk, "").replace(&"0".repeat(64), &"A".repeat(64));
        assert!(parse(up.as_bytes()).is_err());
        let with =
            |extra: &str| index(&pk, "").replacen(r#""name": "HUD","#, &format!(r#""name": "HUD", {extra},"#), 1);
        let good = with(r#""description": "Hearts.", "source_code": "https://git.example/a/hud""#);
        let m = &parse(good.as_bytes()).unwrap().mods[0];
        assert_eq!(
            (m.description.as_deref(), m.source_code.as_deref()),
            (Some("Hearts."), Some("https://git.example/a/hud"))
        );
        assert!(parse(with(r#""source_code": "http://git.example/a/hud""#).as_bytes()).is_err());
        assert!(parse(with(r#""source_code": "https://git.example/a b""#).as_bytes()).is_err());
        assert!(parse(with(r#""description": """#).as_bytes()).is_err());
        // (a description's line breaks are the manifest's: any other control character is refused)
        let lines = parse(with(r#""description": "One.\nTwo.""#).as_bytes()).unwrap();
        assert_eq!(lines.mods[0].description.as_deref(), Some("One.\nTwo."));
        assert!(parse(with(r#""description": "One.\u0007Two.""#).as_bytes()).is_err());
        // (a \r\n is one line break, as the manifest's, and the 1024 bytes are counted once it is; a lone \r is not one)
        let crlf = parse(with(r#""description": "One.\r\nTwo.""#).as_bytes()).unwrap();
        assert_eq!(crlf.mods[0].description.as_deref(), Some("One.\nTwo."));
        let full = format!(r#""description": "{}\r\n""#, "a".repeat(1023));
        assert!(parse(with(&full).as_bytes()).is_ok(), "1024 bytes once its \\r\\n is one");
        assert!(parse(with(r#""description": "One.\rTwo.""#).as_bytes()).is_err());
    }

    #[test]
    fn a_bad_signature_and_a_changed_key() {
        let (sk, pk) = keys(1);
        let (other, pk2) = keys(2);
        let text = index(&pk, "");
        assert!(matches!(verify(text.as_bytes(), &sign(&other, text.as_bytes()), &pk), Err(RepoError::Signature(_))));
        let mut changed = text.clone().into_bytes();
        changed[10] ^= 1;
        assert!(verify(&changed, &sign(&sk, text.as_bytes()), &pk).is_err());
        assert!(verify(text.as_bytes(), b"not base64!", &pk).is_err());
        let file = parse(index(&pk2, "").as_bytes()).unwrap();
        assert!(matches!(check_key(&file, &pk), Err(RepoError::KeyChanged { .. })));
    }

    #[test]
    fn each_default_repo_is_a_git_source_with_a_key() {
        assert!(!DEFAULT_REPOS.is_empty());
        for d in DEFAULT_REPOS {
            assert!(key_ok(d.key), "{}: {}", d.url, d.key);
            assert_eq!(
                crate::sources::origin(d.url, None).unwrap(),
                crate::sources::Origin::RepoFile(d.url.to_owned()),
                "{}: as added, so a removal and an add again name it the same",
                d.url
            );
            assert!(!d.name.is_empty());
            for f in d.former {
                assert_eq!(
                    crate::sources::origin(f, None).unwrap(),
                    crate::sources::Origin::RepoFile((*f).to_owned()),
                    "{f}: a former URL is named as it was added"
                );
            }
        }
        let mut urls: Vec<&str> =
            DEFAULT_REPOS.iter().flat_map(|d| std::iter::once(d.url).chain(d.former.iter().copied())).collect();
        let all = urls.len();
        urls.sort_unstable();
        urls.dedup();
        assert_eq!(urls.len(), all, "a URL is one default repo's, once");
    }
}
