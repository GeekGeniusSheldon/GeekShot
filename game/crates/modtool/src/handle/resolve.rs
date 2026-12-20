//! `resolve` `{mods: [{id, version?}]}`: the load order of a set of mods and what keeps any of them from loading, by
//! the game loader's own resolver (api::loader::resolve, the one the game runs at its start): the launcher's Play step
//! asks before it starts a game.
//!
//! The mods the resolver may choose from are the store's (every release it holds) and the profile's own (`mods/`).
//! The answer: `{order: [id], missing: [...], conflicts: [...], api: [...]}`, each item of the last three with the
//! loader's `code` (`dependency-missing`, `claim`, ...) and its `text`:
//!
//! - `missing`: `{id, needs, range}`: a mod not there at all, or at the pinned version (`needs` itself), or one it
//!   requires that is missing, off, does not load or loads at a version it does not take (`range` the dependency's,
//!   `*` any);
//! - `conflicts`: `{a, b, why}`: two mods that cannot load together (incompatible, a claim, a cycle), or a mod and
//!   what this game lacks (its build, an API feature: `b` names it);
//! - `api`: `{id, wants}`: written for another API (`wants` its `major.minor`) or another Longshot release.
//!
//! The Longshot release is the profile's game folder's (`longshot_version.txt`'s `version=`); without one, a mod's need of a
//! release is not checked.

use api::loader::resolve::{self, Input, ListEntry, OffReason};
use api::manifest::{DepOp, ModManifest, Version};
use serde_json::{Value, json};

use crate::cx::BuilderCx;
use crate::modhook::Task;
use crate::mods_state::Places;
use crate::ops::{OpError, ResolveArgs};
use crate::profile::{self, Profile};

pub(crate) fn run(task: &Task<'_>, cx: &BuilderCx<'_>, args: &ResolveArgs) -> Result<Value, OpError> {
    for (i, m) in args.mods.iter().enumerate() {
        if args.mods[..i].iter().any(|o| o.id == m.id) {
            return Err(OpError::new("bad_args", format!("resolve: {} is named twice", m.id)));
        }
    }
    let mut installed = profile::store_manifests(cx);
    if let Some(dir) = &cx.profile_dir {
        let p = Profile::read(dir)?;
        for e in p.mods() {
            task.check()?;
            // (a mod whose files cannot be read is not there, as for the loader)
            if let Ok(m) = profile::files_of(cx, dir, e).and_then(|f| profile::manifest_of(&f)) {
                installed.push(m);
            }
        }
    }
    // (one per id and version: the store's before the profile's copy of the same release)
    let mut unique: Vec<&ModManifest> = Vec::new();
    for m in &installed {
        if !unique.iter().any(|u| u.id == m.id && u.version == m.version) {
            unique.push(m);
        }
    }
    let list: Vec<ListEntry<'_>> =
        args.mods.iter().map(|m| ListEntry { id: &m.id, enabled: true, version: m.version.as_deref() }).collect();
    let places = Places::of(cx, cx.profile_dir.clone());
    let (release, nightly) = (longshot_release(&places), longshot_nightly(&places));
    let input = Input {
        installed: &unique,
        list: &list,
        // (not known: the highest, and its refusals left out below)
        longshot: release.unwrap_or(resolve::UNRELEASED),
        nightly,
        api: api_version(),
        game_build: None,
        features: None,
    };
    let r = resolve::resolve(&input);
    let order: Vec<&str> = r.order.iter().map(|&i| unique[i].id.as_str()).collect();
    let (mut missing, mut conflicts, mut api) = (Vec::new(), Vec::new(), Vec::new());
    for off in &r.off {
        let other = off.other.clone();
        let base = |v: Value| -> Value {
            let mut v = v;
            v["code"] = off.reason.code().into();
            v["text"] = off.reason.text().into();
            v
        };
        let manifest = unique.iter().find(|m| m.id == off.id);
        match off.reason {
            OffReason::NotInstalled | OffReason::VersionNotInstalled => {
                let pinned = args.mods.iter().find(|m| m.id == off.id).and_then(|m| m.version.clone());
                missing
                    .push(base(json!({"id": off.id, "needs": off.id, "range": pinned.unwrap_or_else(|| "*".into())})));
            }
            OffReason::DependencyMissing
            | OffReason::DependencyVersion
            | OffReason::DependencyDisabled
            | OffReason::DependencyFailed => {
                let range = other.as_deref().and_then(|o| manifest.and_then(|m| range_of(m, o)));
                missing.push(base(json!({"id": off.id, "needs": other, "range": range.unwrap_or_else(|| "*".into())})));
            }
            OffReason::Incompatible
            | OffReason::Claim
            | OffReason::Cycle
            | OffReason::GameBuild
            | OffReason::Feature => {
                conflicts.push(base(json!({"a": off.id, "b": other, "why": off.reason.code()})));
            }
            OffReason::Api => {
                let wants = manifest.and_then(|m| m.api).map(|(a, b)| format!("{a}.{b}"));
                api.push(base(json!({"id": off.id, "wants": wants})));
            }
            OffReason::Longshot if other.as_deref().is_some_and(|o| o.starts_with("nightly-")) => {
                api.push(base(json!({"id": off.id, "wants": other})));
            }
            OffReason::Longshot if release.is_some() => {
                let wants = manifest.and_then(|m| range_of(m, "longshot")).map(|r| format!("longshot {r}"));
                api.push(base(json!({"id": off.id, "wants": wants})));
            }
            OffReason::Longshot => {}
        }
    }
    Ok(json!({ "order": order, "missing": missing, "conflicts": conflicts, "api": api }))
}

/// A dependency's range on `id` as its manifest says it (`>= 1.2.0`, `*` for any).
fn range_of(m: &ModManifest, id: &str) -> Option<String> {
    let d = m.dependencies.iter().find(|d| d.id == id)?;
    let op = match d.op {
        DepOp::Any => return Some("*".into()),
        DepOp::Lt => "<",
        DepOp::Le => "<=",
        DepOp::Eq => "=",
        DepOp::Ge => ">=",
        DepOp::Gt => ">",
    };
    Some(format!("{op} {}", d.version))
}

/// This Longshot's API version, `(major, minor)`.
pub(crate) fn api_version() -> (u32, u32) {
    let mut p = api::bindings::API_VERSION.split('.').map(|n| n.trim().parse::<u32>().unwrap_or(0));
    (p.next().unwrap_or(0), p.next().unwrap_or(0))
}

/// The Longshot release of the game folder read ([`longshot_name`]), `None` for a nightly or a build of a checkout.
pub(crate) fn longshot_release(places: &Places) -> Option<Version> {
    longshot_name(places).map(|n| resolve::release_of(&n)).filter(|v| *v != resolve::UNRELEASED)
}

/// Its nightly number, `None` for a release or a build of a checkout.
pub(crate) fn longshot_nightly(places: &Places) -> Option<u32> {
    longshot_name(places).and_then(|n| resolve::nightly_of(&n))
}

/// The name of the Longshot a profile plays: the `version=` line (`v4.0.0`, `4.0.0 (...)`, `nightly-70-1a2b3c4d`) of
/// the `longshot_version.txt` in the game folder read (the one built for its code mods, or of a standalone copy's
/// `LONGSHOT_BUILDS_DIR`: [`Places::game_dir`]), else in the version folder itself.
pub(crate) fn longshot_name(places: &Places) -> Option<String> {
    [Some(&places.game_dir), places.version_dir.as_ref()].into_iter().flatten().find_map(|d| {
        let text = std::fs::read_to_string(d.join("longshot_version.txt")).ok()?;
        text.lines().find_map(|l| l.trim().strip_prefix("version=")).map(str::to_owned)
    })
}
