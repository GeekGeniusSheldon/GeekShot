//! Resolve with the same versions, API and features as a game, including a release not yet installed.
use super::*;
use crate::handle::resolve::longshot_name;
use api::loader::resolve::{self, Input, ListEntry};
use serde::Deserialize;

#[derive(Deserialize)]
struct Info {
    version: String,
    api: String,
    features: Vec<String>,
    game_build: Option<String>,
    system_mods: Option<std::collections::BTreeMap<String, String>>,
}

// A system dependency belongs to the target builder. No pack may bundle a system mod.
fn systems() -> &'static std::collections::BTreeMap<String, String> {
    static SYSTEMS: std::sync::OnceLock<std::collections::BTreeMap<String, String>> = std::sync::OnceLock::new();
    SYSTEMS.get_or_init(|| {
        use api::system::built::{SYSTEM_FILES, SYSTEM_MODS, SYSTEM_ON};
        let mut versions = std::collections::BTreeMap::new();
        for (_, _, m) in api::system::native_ok() {
            versions.insert(m.id.to_string(), m.version.to_string());
        }
        for (entry, files) in SYSTEM_MODS.iter().zip(SYSTEM_FILES.iter()) {
            if entry.flags & SYSTEM_ON != 0
                && let Some((_, bytes)) = files.iter().find(|(path, _)| *path == "mod.toml")
                && let Ok(m) = api::manifest::parse_toml(bytes, api::manifest::Reader::System)
            {
                versions.insert(m.id, m.version.to_string());
            }
        }
        versions
    })
}

pub(super) fn current(cx: &BuilderCx<'_>, version: Option<&str>) -> Value {
    let local = cx.version_dir.as_deref().and_then(|dir| {
        let record =
            fs::read(dir.join("version.json")).ok().and_then(|bytes| serde_json::from_slice::<Value>(&bytes).ok());
        record
            .as_ref()
            .and_then(|r| r["version"].as_str())
            .map(str::to_owned)
            // (a release's number or a nightly's whole name; a build of a checkout's says neither)
            .or_else(|| {
                let name = longshot_name(&crate::mods_state::Places::of(cx, cx.profile_dir.clone()))?;
                match resolve::release_of(&name) {
                    resolve::UNRELEASED => resolve::nightly_of(&name).map(|_| name),
                    release => Some(release.to_string()),
                }
            })
    });
    json!({"version":version.or(local.as_deref()).unwrap_or("main"),"api":api::bindings::API_VERSION,"features":features(),"system_mods":systems(),"game_build":game_files::checks::SUPPORTED_BUILD})
}

/// The features a player's game of the supported build has with this release, as the game judges them at its start
/// ([`api::services::features::present`]). No game runs here, so the stand-in host poses as that build: its id, which
/// places the sites its site table names, and the named locations the site tables give it, which the lift checks the
/// game has. It does so on a thread of its own, leaving the caller's stand-in as it was.
fn features() -> Vec<String> {
    let build = game_files::checks::SUPPORTED_BUILD_ID;
    std::thread::scope(|s| {
        s.spawn(|| {
            host_sys::fake::set_build("", build);
            game_core::locations::fake::set_for_build(build);
            api::services::features::present(
                true,
                api::services::host::Drawn {
                    prompts: true,
                    effects: true,
                    world: true,
                    models: true,
                    programs: true,
                    coat: true,
                    map: false,
                },
            )
        })
        .join()
    })
    .unwrap_or_else(|panic| std::panic::resume_unwind(panic))
}

pub(super) fn number(s: &str) -> Option<Version> {
    Version::parse(s.trim_start_matches('v'), false)
}

fn reports(a: &Args) -> Result<Vec<Info>> {
    a.values("--version-info").map(|path| serde_json::from_slice(&read(Path::new(path))?).map_err(failed)).collect()
}

fn portable(mods: &[ModManifest]) -> Vec<ModManifest> {
    let mut portable = mods.to_vec();
    for m in &mut portable {
        m.dependencies.retain(|dep| !dep.id.starts_with("system/"));
    }
    portable
}

fn resolve_list(info: &Info, list: &[ListEntry<'_>], mods: &[ModManifest]) -> Result<Vec<(String, String)>> {
    let api = info.api.split_once('.').ok_or_else(|| failed("expected major.minor"))?;
    let features: Vec<_> = info.features.iter().map(String::as_str).collect();
    for m in mods.iter().filter(|m| list.iter().any(|e| e.enabled && e.id == m.id)) {
        for dep in m.dependencies.iter().filter(|d| d.id.starts_with("system/")) {
            let Some(systems) = &info.system_mods else {
                return Ok(vec![(m.id.clone(), format!("No system mod information for {}", dep.id))]);
            };
            let problem = match systems.get(&dep.id) {
                None => dep.kind.needs(),
                Some(version) => {
                    dep.kind == api::manifest::DepKind::Incompatible || !number(version).is_some_and(|v| dep.takes(v))
                }
            };
            if problem {
                return Ok(vec![(m.id.clone(), format!("{}: incompatible system dependency {}", m.id, dep.id))]);
            }
        }
    }
    let version = number(&info.version);
    let mut portable = portable(mods);
    if version.is_none() {
        for m in &mut portable {
            m.dependencies.retain(|d| !d.is_longshot());
        }
    }
    let installed: Vec<_> = portable.iter().collect();
    let input = Input {
        installed: &installed,
        list,
        longshot: version.unwrap_or(resolve::UNRELEASED),
        nightly: resolve::nightly_of(&info.version),
        api: (api.0.parse().map_err(failed)?, api.1.parse().map_err(failed)?),
        game_build: info.game_build.as_deref(),
        features: Some(&features),
    };
    Ok(resolve::resolve(&input)
        .off
        .into_iter()
        .map(|o| {
            (
                o.id.clone(),
                format!("{}: {} {}", o.id, o.reason.text(), o.other.unwrap_or_default()).trim_end().to_owned(),
            )
        })
        .collect())
}

pub(super) fn validate(cx: &BuilderCx<'_>, m: &Manifest, mods: &[ModManifest], a: &Args) -> Result<()> {
    let mut infos = reports(a)?;
    let range = format::range(&m.longshot)?;
    infos.retain(|i| number(&i.version).is_none_or(|v| range.takes(v)));
    // The index may have no release records yet. Only the index fallback asks the
    // checking builder about its own API. A file can target a different installation.
    if infos.is_empty() && a.value("--mod-dir").is_some() && a.value("--version-info").is_none() {
        infos.push(serde_json::from_value(current(cx, None)).map_err(failed)?);
    }
    let rows: Vec<_> =
        m.mods.iter().map(|p| ListEntry { id: &p.id, version: Some(&p.version), enabled: p.on }).collect();
    let portable = portable(mods);
    let installed: Vec<_> = portable.iter().collect();
    if let Some(off) = resolve::resolve_set(&installed, &rows).off.first() {
        return Err(failed(format!("{}: {} {}", off.id, off.reason.text(), off.other.as_deref().unwrap_or(""))));
    }
    for info in infos {
        if let Some((_, reason)) = resolve_list(&info, &rows, mods)?.first() {
            return Err(failed(format!("{}: {reason}", info.version)));
        }
    }
    Ok(())
}

/// `modpack check`'s look at the pack's mods: each pin's manifest found (bundled, under `--mod-dir`, or the builder's
/// own) and matched, then the set checked as a profile resolves it. Its answer: the GameBanana pins left unchecked
/// (`--mod-dir` with no `mod.toml` for one: the index can't hold GameBanana's files). Each still stands in the set by
/// its declared id, version and switch, with no needs of its own, so a mod that depends on it resolves.
pub(super) fn check(cx: &BuilderCx<'_>, p: &Package, a: &Args) -> Result<Vec<String>> {
    let mut mods = Vec::new();
    let mut unchecked = Vec::new();
    for pin in &p.manifest.mods {
        let m = if let Some(m) = p.bundled.get(&pin.id) {
            m.clone()
        } else if let Some(root) = a.value("--mod-dir") {
            let path = Path::new(root).join(&pin.id).join(&pin.version).join("mod.toml");
            if pin.gamebanana.is_some() && !path.is_file() {
                unchecked.push(pin.id.clone());
                // (ids and versions are checked by the pack's format: nothing in them needs quoting)
                let stand_in = format!("id = \"{0}\"\nname = \"{0}\"\nversion = \"{1}\"\n", pin.id, pin.version);
                mods.push(
                    api::manifest::parse_toml(stand_in.as_bytes(), api::manifest::Reader::Player).map_err(failed)?,
                );
                continue;
            }
            api::manifest::parse_toml(&read(&path)?, api::manifest::Reader::Player).map_err(failed)?
        } else {
            let e = Entry::new(&pin.id, &pin.pin(), pin.on);
            let Ok(files) = profile::files_of(cx, Path::new(""), &e) else { continue };
            profile::manifest_of(&files)?
        };
        if m.id != pin.id || m.version.to_string() != pin.version {
            return Err(failed(format!("{} does not match its pin", pin.id)));
        }
        p.validate_member(&m)?;
        mods.push(m);
    }
    if mods.len() == p.manifest.mods.len() {
        validate(cx, &p.manifest, &mods, a)?;
    }
    Ok(unchecked)
}

pub(super) fn fits(cx: &BuilderCx<'_>, dir: &Path, a: &Args, words: &[String]) -> Result<Value> {
    let profile = Profile::read(dir)?;
    let mut mods = Vec::new();
    let mut names = Vec::new();
    for e in profile.mods().iter().filter(|e| e.on()) {
        if e.id().starts_with("system/") {
            continue;
        }
        names.push(e.id());
        if let Ok(m) = profile::files_of(cx, dir, e).and_then(|f| profile::manifest_of(&f)) {
            mods.push(m)
        }
    }
    let list: Vec<_> = names.iter().map(|n| ListEntry { id: n, enabled: true, version: None }).collect();
    let path = dir.join("release/modpack.toml");
    let range = if parent(dir).is_some() && path.is_file() {
        Some(Manifest::parse(&read(&path)?, false)?.longshot)
    } else {
        None
    };
    let mut infos = reports(a)?;
    let mut local: Info = serde_json::from_value(current(cx, None)).map_err(failed)?;
    // A local switch can disable a built-in mod that normally ships enabled.
    // Apply it to each candidate without changing its published defaults.
    for entry in profile.mods().iter().filter(|e| !e.on() && e.id().starts_with("system/")) {
        for info in infos.iter_mut().chain(std::iter::once(&mut local)) {
            if let Some(systems) = &mut info.system_mods {
                systems.remove(&entry.id());
            }
        }
    }
    let mut versions: Vec<_> =
        a.values("--versions").flat_map(|v| v.split(',')).chain(words.iter().map(String::as_str)).collect();
    if versions.is_empty() {
        versions.extend(infos.iter().map(|i| i.version.as_str()));
    }
    if versions.is_empty() {
        versions.push(&local.version);
    }
    let mut results = Vec::new();
    for v in versions {
        let info =
            infos.iter().find(|i| i.version == v || number(v).is_some() && number(&i.version) == number(v)).or_else(
                || (v == local.version || number(v).is_some() && number(v) == number(&local.version)).then_some(&local),
            );
        let mut reason = String::new();
        let mut fits = Some(true);
        if let (Some(s), Some(n)) = (&range, number(v))
            && !format::range(s)?.takes(n)
        {
            fits = Some(false);
            reason = format!("Needs Longshot {s}");
        } else if info.is_some_and(|i| i.system_mods.is_none())
            && mods.iter().any(|m| m.dependencies.iter().any(|d| d.id.starts_with("system/")))
        {
            fits = None;
            reason = "No system mod information for this version".into();
        } else if let Some(i) = info {
            if let Some((_, why)) = resolve_list(i, &list, &mods)?.first() {
                fits = Some(false);
                reason = why.clone();
            }
        } else {
            fits = None;
            reason = if number(v).is_none() {
                "Cannot be checked until built"
            } else {
                "No compatibility information for this version"
            }
            .into();
        }
        results.push(json!({"version":v,"fits":fits,"reason":reason}));
    }
    Ok(json!({"versions":results}))
}
