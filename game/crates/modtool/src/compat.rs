//! Which release of a mod an install or an update takes: the newest that loads here, by the loader's own check of a
//! mod alone ([`api::loader::resolve::own_check`]: the API, `longshot >= ...`, `minNightly`, `game.builds`, `requires`), read from
//! what the source's listing says of each release. A newer release that would not load is held back, with why
//! ("1.3.0 needs Longshot >= 4.2.0; this is 4.1.0"), and never offered as an update.
//!
//! Betas (`"prerelease": true` in a repo's index) are offered only for the mods the player asked betas of
//! ([`Betas`], the `beta` op), and then only as one more candidate: the newest release that loads wins, beta or not
//! (a newer stable beats an older beta). A dependency never resolves to a beta.

use std::collections::BTreeSet;
use std::path::PathBuf;

use api::loader::resolve::{self, Needs, OffReason};
use api::manifest::{Dep, Version};
use serde::{Deserialize, Serialize};

use crate::cx::BuilderCx;
use crate::ops::OpError;
use crate::repo::{Release, RepoMod};
use crate::sources::{Place, Source};

/// The Longshot and game a release is judged for.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Here {
    /// This Longshot's release ([`resolve::UNRELEASED`] for a nightly, a checkout's build or one not known).
    pub longshot: Version,
    /// Its nightly number, `None` when it is not a nightly.
    pub nightly: Option<u32>,
    /// Its API version, `(major, minor)`.
    pub api: (u32, u32),
    /// The game build it supports: its whole id, as the game's loader has it ([`resolve::same_build`]).
    pub game_build: Option<String>,
    /// The API features it has: every feature this API knows. Whether this game build places a feature's hooks, and
    /// whether one player's renderer draws it, only the game knows (the builder has no game running): the loader
    /// says so at the start, and a release is never held back for it here.
    pub features: Vec<String>,
}

impl Here {
    /// This builder's: the release its profile's game folder says (`longshot_version.txt`), else the one the builder
    /// carries (before its first game build), its API, its game build and features.
    #[must_use]
    pub fn of(cx: &BuilderCx<'_>) -> Self {
        let places = crate::mods_state::Places::of(cx, cx.profile_dir.clone());
        let game = crate::handle::resolve::longshot_name(&places);
        // (the first that says which: a build of a checkout's name says neither)
        let (longshot, nightly) = [game.as_deref(), cx.release.as_deref()]
            .into_iter()
            .flatten()
            .map(|n| (resolve::release_of(n), resolve::nightly_of(n)))
            .find(|(release, nightly)| *release != resolve::UNRELEASED || nightly.is_some())
            .unwrap_or((resolve::UNRELEASED, None));
        Here {
            longshot,
            nightly,
            api: crate::handle::resolve::api_version(),
            game_build: Some(game_files::checks::SUPPORTED_BUILD_ID.to_owned()),
            features: api::bindings::Feature::ALL.iter().map(|f| f.name().to_owned()).collect(),
        }
    }

    /// Whether `r` loads here, alone: why not when it does not.
    pub fn check(&self, r: &Release) -> Result<(), Held> {
        let deps: Vec<Dep> = r.dependencies.iter().filter_map(|d| Dep::parse(d).ok()).collect();
        // (a 0.x API's release that gives no minor: not told, as `repo::fits` says)
        let api = match r.api_minor {
            Some(minor) => Some((r.api, minor)),
            None if r.api == 0 && self.api.0 == 0 => None,
            None => Some((r.api, 0)),
        };
        let needs = Needs {
            api,
            dependencies: &deps,
            min_nightly: r.min_nightly,
            builds: &r.game_builds,
            requires: &r.requires,
        };
        let features: Vec<&str> = self.features.iter().map(String::as_str).collect();
        let here = resolve::Here {
            longshot: self.longshot,
            nightly: self.nightly,
            api: self.api,
            game_build: self.game_build.as_deref(),
            features: Some(&features),
        };
        match resolve::own_check(&needs, &here) {
            None => Ok(()),
            Some((reason, other)) => Err(Held::new(r, reason, other, self)),
        }
    }
}

/// Why a release does not load here.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Held {
    /// The loader's reason (`api`, `longshot`, `game-build`, `feature`).
    pub reason: OffReason,
    /// What it says, for the player: "1.3.0 needs Longshot >= 4.2.0; this is 4.1.0".
    pub text: String,
}

impl Held {
    fn new(r: &Release, reason: OffReason, other: Option<String>, here: &Here) -> Self {
        let v = &r.version;
        let this = match here.nightly {
            Some(n) => format!("this is nightly-{n}"),
            None if here.longshot == resolve::UNRELEASED => "this is a nightly".to_owned(),
            None => format!("this is {}", here.longshot),
        };
        let text = match reason {
            OffReason::Api => {
                let wants = r.api_minor.map_or_else(|| r.api.to_string(), |m| format!("{}.{m}", r.api));
                format!("{v} is for mod API {wants}; this Longshot runs {}.{}", here.api.0, here.api.1)
            }
            OffReason::Longshot => {
                let nightly = other.filter(|o| o.starts_with("nightly-")).map(|o| format!("{o} or later"));
                let range = r
                    .dependencies
                    .iter()
                    .find(|t| Dep::parse(t).is_ok_and(|d| d.is_longshot() && !d.takes(here.longshot)))
                    .map(|t| t.trim().replacen("longshot", "Longshot", 1));
                let range = nightly.or(range).unwrap_or_else(|| "another Longshot".to_owned());
                format!("{v} needs {range}; {this}")
            }
            OffReason::GameBuild => format!("{v} is for another game build than this Longshot's"),
            OffReason::Feature => format!(
                "{v} needs the API feature {}, which this Longshot does not have",
                other.as_deref().unwrap_or("?")
            ),
            other => format!("{v}: {}", other.text()),
        };
        Held { reason, text }
    }
}

/// What a mod's listing offers this player ([`pick`]).
#[derive(Debug, Clone, Default)]
pub struct Picked<'a> {
    /// The newest release that loads here: what an install or an update takes (`None`: none does, or the source has
    /// none to offer).
    pub release: Option<&'a Release>,
    /// The newest release this player would be offered if it loaded here, when it is newer than `release`, and why it
    /// does not.
    pub held: Option<(&'a Release, Held)>,
}

/// The release of `m` an install or an update takes from source `s`: never a withdrawn one; a beta only when `beta`
/// (the player asked for this mod's betas); a followed branch's newest commit first when it loads. The newest that
/// loads here; and the newest held back, when one newer than that is held back.
#[must_use]
pub fn pick<'a>(m: &'a RepoMod, s: &Source, here: &Here, beta: bool) -> Picked<'a> {
    let parse = |r: &Release| Version::parse(&r.version, false);
    if s.follow_branch
        && let Some(r) = m.releases.iter().find(|r| r.prerelease && !r.withdrawn)
    {
        match here.check(r) {
            Ok(()) => return Picked { release: Some(r), held: None },
            // (the branch's commit does not load here: the newest release that does, the commit said held back)
            Err(h) => {
                let release = newest_loading(m, here, false);
                return Picked { release, held: Some((r, h)) };
            }
        }
    }
    let release = newest_loading(m, here, beta);
    let floor = release.and_then(parse);
    let held = m
        .releases
        .iter()
        .filter(|r| !r.withdrawn && (beta || !r.prerelease))
        .filter(|r| floor.is_none_or(|f| parse(r).is_some_and(|v| v > f)))
        .max_by_key(|r| parse(r))
        .and_then(|r| here.check(r).err().map(|h| (r, h)));
    Picked { release, held }
}

/// The newest release of `m` that loads here, betas among them when `beta`: never a withdrawn one.
fn newest_loading<'a>(m: &'a RepoMod, here: &Here, beta: bool) -> Option<&'a Release> {
    m.releases
        .iter()
        .filter(|r| !r.withdrawn && (beta || !r.prerelease) && here.check(r).is_ok())
        .max_by_key(|r| Version::parse(&r.version, false))
}

/// The mods the player asked betas of (`<cache>/mods/betas.json`, `{"v": 1, "mods": ["owner/name", ...]}`): the Mods
/// page's "Get beta versions", the `beta` op. Its own file, so a builder that does not know it neither reads it nor
/// drops it.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct Betas {
    /// The format: 1.
    pub v: u32,
    /// The mods' ids.
    pub mods: BTreeSet<String>,
}

impl Betas {
    fn path(place: &Place) -> PathBuf {
        place.root.join("betas.json")
    }

    /// The file read, for a listing: none, or one this builder cannot read, is no betas.
    #[must_use]
    pub fn read(place: &Place) -> Self {
        Self::load(place).unwrap_or_else(|_| Self::none())
    }

    fn none() -> Self {
        Betas { v: 1, mods: BTreeSet::new() }
    }

    /// The file read, for a change: none is no betas, but one that does not read (a newer builder's format, a broken
    /// file, a read refused) is an error, never written over with this change alone.
    fn load(place: &Place) -> Result<Self, OpError> {
        let path = Self::path(place);
        let bytes = match std::fs::read(&path) {
            Ok(b) => b,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Self::none()),
            Err(e) => return Err(OpError::new("failed", format!("{}: {e}", path.display()))),
        };
        serde_json::from_slice::<Betas>(&bytes).ok().filter(|b| b.v == 1).ok_or_else(|| {
            OpError::new(
                "failed",
                format!("{} is not a list of betas this Longshot reads (one of a newer Longshot?)", path.display()),
            )
        })
    }

    /// The store's lock for a change of the list, held until it is dropped: two builders on one cache (two profiles,
    /// the launcher and a game) change it one after the other, neither dropping the other's change. Its file is in the
    /// store's `tmp/`.
    fn lock(place: &Place) -> Result<std::fs::File, OpError> {
        let dir = place.root.join("tmp");
        let failed = |e: std::io::Error| OpError::new("failed", format!("{}: {e}", dir.display()));
        std::fs::create_dir_all(&dir).map_err(failed)?;
        let file = std::fs::OpenOptions::new()
            .create(true)
            .truncate(false)
            .write(true)
            .open(dir.join("betas.lock"))
            .map_err(failed)?;
        file.lock().map_err(failed)?;
        Ok(file)
    }

    /// Whether the player asked betas of `id`.
    #[must_use]
    pub fn of(&self, id: &str) -> bool {
        self.mods.contains(id)
    }

    /// Betas of `id` asked for (`on`) or not, written: whether that changed anything.
    pub fn set(place: &Place, id: &str, on: bool) -> Result<bool, OpError> {
        let _lock = Self::lock(place)?;
        let mut b = Self::load(place)?;
        let changed = if on { b.mods.insert(id.to_owned()) } else { b.mods.remove(id) };
        if changed {
            let mut text = serde_json::to_vec_pretty(&b).map_err(|e| OpError::new("failed", e.to_string()))?;
            text.push(b'\n');
            build_base::fsx::write_atomic(&Self::path(place), &text)
                .map_err(|e| OpError::new("failed", e.to_string()))?;
        }
        Ok(changed)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn here() -> Here {
        Here {
            longshot: Version::new(4, 1, 0),
            nightly: None,
            api: (0, 7),
            game_build: Some("e0f3ccfa".into()),
            features: vec!["player.state.life".into()],
        }
    }

    fn rel(version: &str) -> Release {
        Release { version: version.into(), api: 0, api_minor: Some(7), ..Release::default() }
    }

    fn of(releases: Vec<Release>) -> RepoMod {
        RepoMod { id: "a/b".into(), releases, ..RepoMod::default() }
    }

    fn source() -> Source {
        Source {
            url: "https://x/longshot-repo.json".into(),
            path: None,
            kind: crate::sources::Kind::Repo,
            name: "x".into(),
            key: None,
            follow_branch: false,
            fetched: None,
            error: None,
        }
    }

    #[test]
    fn each_need_holds_a_release_back_with_why() {
        let h = here();
        assert_eq!(h.check(&rel("1.0.0")), Ok(()));
        let longshot = Release { dependencies: vec!["longshot >= 4.2.0".into()], ..rel("1.3.0") };
        let held = h.check(&longshot).unwrap_err();
        assert_eq!(
            (held.reason, held.text.as_str()),
            (OffReason::Longshot, "1.3.0 needs Longshot >= 4.2.0; this is 4.1.0")
        );
        let ok = Release { dependencies: vec!["longshot >= 4.1.0".into(), "c/d >= 9.0.0".into()], ..rel("1.0.0") };
        assert_eq!(h.check(&ok), Ok(()), "only the longshot dependency is this check's");
        let api = Release { api_minor: Some(8), ..rel("2.0.0") };
        assert_eq!(h.check(&api).unwrap_err().text, "2.0.0 is for mod API 0.8; this Longshot runs 0.7");
        assert_eq!(
            h.check(&Release { api_minor: None, ..rel("2.0.0") }),
            Ok(()),
            "a 0.x API without a minor: not told"
        );
        assert_eq!(h.check(&Release { api: 1, api_minor: None, ..rel("2.0.0") }).unwrap_err().reason, OffReason::Api);
        let build = Release { game_builds: vec!["0123456789abcdef".into()], ..rel("1.1.0") };
        assert_eq!(h.check(&build).unwrap_err().reason, OffReason::GameBuild);
        assert_eq!(h.check(&Release { game_builds: vec!["e0f3ccfa".into()], ..rel("1.1.0") }), Ok(()));
        assert_eq!(h.check(&Release { game_builds: vec!["*".into()], ..rel("1.1.0") }), Ok(()));
        let feature = Release { requires: vec!["player.state.magic".into()], ..rel("1.2.0") };
        assert_eq!(
            h.check(&feature).unwrap_err().text,
            "1.2.0 needs the API feature player.state.magic, which this Longshot does not have"
        );
        assert_eq!(h.check(&Release { requires: vec!["player.state.life".into()], ..rel("1.2.0") }), Ok(()));
    }

    #[test]
    fn a_nightly_takes_every_lower_bound() {
        let h = Here { longshot: resolve::UNRELEASED, ..here() };
        assert_eq!(h.check(&Release { dependencies: vec!["longshot >= 9.0.0".into()], ..rel("1.0.0") }), Ok(()));
        let held = h.check(&Release { dependencies: vec!["longshot < 5.0.0".into()], ..rel("1.0.0") }).unwrap_err();
        assert_eq!(held.text, "1.0.0 needs Longshot < 5.0.0; this is a nightly");
    }

    #[test]
    fn a_nightly_older_than_min_nightly_holds_a_release_back_and_nothing_else_is_judged_by_it() {
        let at = |nightly: Option<u32>| Here { longshot: resolve::UNRELEASED, nightly, ..here() };
        // (how a mod says both: the release that will have what it needs, and the nightly that has it first)
        let r = Release { dependencies: vec!["longshot >= 4.3.0".into()], min_nightly: Some(1748), ..rel("1.3.0") };
        let held = at(Some(1747)).check(&r).unwrap_err();
        assert_eq!(
            (held.reason, held.text.as_str()),
            (OffReason::Longshot, "1.3.0 needs nightly-1748 or later; this is nightly-1747")
        );
        assert_eq!(at(Some(1748)).check(&r), Ok(()));
        assert_eq!(at(None).check(&r), Ok(()), "a build of a checkout has no number");
        let stable = Here { longshot: Version::new(4, 2, 0), ..here() }.check(&r).unwrap_err();
        assert_eq!(stable.text, "1.3.0 needs Longshot >= 4.3.0; this is 4.2.0");
        assert_eq!(Here { longshot: Version::new(4, 3, 0), ..here() }.check(&r), Ok(()));
    }

    #[test]
    fn the_newest_that_loads_is_taken_and_a_newer_one_held_back() {
        let h = here();
        let needs = |v: &str, l: &str| Release { dependencies: vec![format!("longshot >= {l}")], ..rel(v) };
        let m = of(vec![rel("1.0.0"), rel("1.2.0"), needs("1.3.0", "4.2.0"), needs("1.4.0", "4.3.0")]);
        let p = pick(&m, &source(), &h, false);
        assert_eq!(p.release.map(|r| r.version.as_str()), Some("1.2.0"));
        let (r, why) = p.held.unwrap();
        assert_eq!((r.version.as_str(), why.text.as_str()), ("1.4.0", "1.4.0 needs Longshot >= 4.3.0; this is 4.1.0"));
        // (none loads: nothing taken, the newest held)
        let none = of(vec![needs("2.0.0", "5.0.0")]);
        let p = pick(&none, &source(), &h, false);
        assert!(p.release.is_none());
        assert_eq!(p.held.unwrap().0.version, "2.0.0");
        // (the newest loads: nothing held)
        assert!(pick(&of(vec![rel("1.0.0"), needs("0.9.0", "9.0.0")]), &source(), &h, false).held.is_none());
    }

    #[test]
    fn betas_only_when_asked_and_the_newest_wins() {
        let h = here();
        let beta = |v: &str| Release { prerelease: true, ..rel(v) };
        let m = of(vec![rel("1.0.0"), beta("1.1.0")]);
        assert_eq!(pick(&m, &source(), &h, false).release.unwrap().version, "1.0.0");
        assert_eq!(pick(&m, &source(), &h, true).release.unwrap().version, "1.1.0");
        // (a newer stable beats an older beta)
        let m = of(vec![beta("1.1.0"), rel("1.2.0")]);
        assert_eq!(pick(&m, &source(), &h, true).release.unwrap().version, "1.2.0");
        // (a beta that does not load is held back only for one who asked betas)
        let m = of(vec![rel("1.0.0"), Release { api_minor: Some(9), ..beta("1.1.0") }]);
        assert!(pick(&m, &source(), &h, false).held.is_none());
        assert_eq!(pick(&m, &source(), &h, true).held.unwrap().0.version, "1.1.0");
        // (withdrawn: never)
        let m = of(vec![rel("1.0.0"), Release { withdrawn: true, ..beta("1.1.0") }]);
        assert_eq!(pick(&m, &source(), &h, true).release.unwrap().version, "1.0.0");
    }

    #[test]
    fn a_followed_branch_commit_that_does_not_load_falls_back() {
        let h = here();
        let s = Source { follow_branch: true, kind: crate::sources::Kind::Mod, ..source() };
        let head = Release { prerelease: true, requires: vec!["gfx.unknown".into()], ..rel("1.1.0") };
        let m = of(vec![head, rel("1.0.0")]);
        let p = pick(&m, &s, &h, false);
        assert_eq!(p.release.unwrap().version, "1.0.0");
        assert!(p.held.unwrap().0.prerelease);
        let m = of(vec![Release { prerelease: true, ..rel("1.0.0") }, rel("1.0.0")]);
        assert!(pick(&m, &s, &h, false).release.unwrap().prerelease, "the branch's commit, when it loads");
    }

    #[test]
    fn the_beta_list_is_its_own_file() {
        let dir = crate::testing::Scratch::new("compat-betas");
        let place = Place { root: dir.path().to_path_buf() };
        assert!(!Betas::read(&place).of("a/b"));
        assert!(Betas::set(&place, "a/b", true).unwrap());
        assert!(!Betas::set(&place, "a/b", true).unwrap());
        assert!(Betas::read(&place).of("a/b"));
        assert!(Betas::set(&place, "a/b", false).unwrap());
        assert!(!Betas::read(&place).of("a/b"));
        let newer = r#"{"v": 2, "mods": ["a/b"], "more": 1}"#;
        std::fs::write(dir.path().join("betas.json"), newer).unwrap();
        assert!(!Betas::read(&place).of("a/b"), "a format it does not read: none, for a listing");
        assert!(Betas::set(&place, "c/d", true).is_err(), "never written over by a change");
        assert_eq!(std::fs::read_to_string(dir.path().join("betas.json")).unwrap(), newer);
    }

    #[test]
    fn two_changes_at_once_both_land() {
        let dir = crate::testing::Scratch::new("compat-betas-race");
        let root = dir.path().to_path_buf();
        let threads: Vec<_> = (0..8)
            .map(|i| {
                let place = Place { root: root.clone() };
                std::thread::spawn(move || Betas::set(&place, &format!("a/m{i}"), true).unwrap())
            })
            .collect();
        for t in threads {
            assert!(t.join().unwrap());
        }
        assert_eq!(Betas::read(&Place { root }).mods.len(), 8);
    }

    #[test]
    fn here_is_this_builder_before_its_first_game_build() {
        let b = crate::testing::FakeBuilder::new("compat-here");
        let at = |release: Option<&str>| {
            let b = crate::testing::FakeBuilder {
                release: release.map(str::to_owned),
                ..crate::testing::FakeBuilder::new("compat-here-r")
            };
            b.with(Here::of)
        };
        assert_eq!(b.with(Here::of).longshot, resolve::UNRELEASED, "a developer's build");
        assert_eq!(at(Some("v4.1.0")).longshot, Version::new(4, 1, 0), "the release it carries, no game built yet");
        let nightly = at(Some("nightly-70-1a2b3c4d"));
        assert_eq!((nightly.longshot, nightly.nightly), (resolve::UNRELEASED, Some(70)));
        assert_eq!(at(Some("v4.1.0")).nightly, None);
        // (the game the profile plays, over the builder's own name: here a standalone copy's builds folder)
        let s = crate::testing::Scratch::new("compat-here-builds");
        s.write("builds/default/longshot_version.txt", "version=nightly-69-1a2b3c4d\n");
        let played = crate::testing::FakeBuilder {
            release: Some("nightly-70-1a2b3c4d".into()),
            version_dir: Some(s.path().join("version")),
            builds_dir: Some(s.path().join("builds")),
            ..crate::testing::FakeBuilder::new("compat-here-p")
        };
        assert_eq!(played.with(Here::of).nightly, Some(69));
        let h = b.with(Here::of);
        // (a hook-backed feature: the builder runs no game, so every feature this API knows counts)
        assert_eq!(h.check(&Release { requires: vec!["actors.list".into()], ..rel_of(&h, "1.0.0") }), Ok(()));
        assert!(h.check(&Release { requires: vec!["no.such.feature".into()], ..rel_of(&h, "1.0.0") }).is_err());
        // (a mod tied to the game's whole build id, as the game knows it)
        let whole = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";
        assert_eq!(h.check(&Release { game_builds: vec![whole.into()], ..rel_of(&h, "1.0.0") }), Ok(()));
        assert_eq!(h.check(&Release { game_builds: vec!["e0f3ccfa".into()], ..rel_of(&h, "1.0.0") }), Ok(()));
        let other = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3349";
        assert!(h.check(&Release { game_builds: vec![other.into()], ..rel_of(&h, "1.0.0") }).is_err());
    }

    fn rel_of(h: &Here, version: &str) -> Release {
        Release { version: version.into(), api: h.api.0, api_minor: Some(h.api.1), ..Release::default() }
    }
}
