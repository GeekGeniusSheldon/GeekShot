//! Profile-scoped mod packs. Release files are immutable. The working list is an ordinary mod profile.
mod catalog;
mod disk;
mod format;
mod merge;
mod versions;

use crate::args::Args;
use crate::error::{Error, Result};
use crate::profile::{self, Entry, Pin, Profile};
use crate::{BuilderCx, Out, OutputMode, net, repo, service, sources};
use api::manifest::{ModManifest, Version};
use build_base::fsx;
use disk::{installed, metadata, write_json};
use format::{Manifest, Member, Package};
use serde_json::{Value, json};
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};

fn failed(e: impl std::fmt::Display) -> Error {
    Error::Failed(e.to_string())
}
fn read(p: &Path) -> Result<Vec<u8>> {
    fs::read(p).map_err(|e| Error::io(p, e))
}
fn required<'a>(a: &'a Args, name: &str) -> Result<&'a str> {
    a.value(name).ok_or_else(|| Error::Usage(format!("expected {name}")))
}

/// Parent profile of an installed mod pack, for the settings and environment shared with it.
#[must_use]
pub fn parent(dir: &Path) -> Option<&Path> {
    let root = dir.parent()?;
    (root.file_name()? == "modpacks" && dir.join("modpack.json").is_file()).then(|| root.parent()).flatten()
}

/// Resolve a single installed pack folder, with no traversal or links.
pub fn resolve(profile: &Path, name: &str) -> Result<PathBuf> {
    if name.starts_with('.') || name.contains(['/', '\\']) || content::archive::check_file_name(name).is_err() {
        return Err(failed("expected an installed pack folder name"));
    }
    let root = profile.join("modpacks");
    let dir = root.join(name);
    for path in [&root, &dir] {
        if !path.symlink_metadata().is_ok_and(|m| m.is_dir()) {
            return Err(failed(format!("not an installed pack: {name}")));
        }
    }
    metadata(&dir)?;
    if !dir.join("profile.json").is_file() {
        return Err(failed("missing pack profile"));
    }
    Ok(dir)
}

/// Check the actual installed builder before preparing a pack or starting it from the command line.
pub fn require_fit(cx: &BuilderCx<'_>) -> Result<()> {
    let report = versions::fits(cx, &profile::dir_of(cx)?, &Args::default(), &[])?;
    let row = &report["versions"][0];
    if row["fits"] != true {
        return Err(failed(row["reason"].as_str().unwrap_or("pack is incompatible")));
    }
    Ok(())
}

/// Pin a prepared game folder only once the build succeeded.
pub fn remember(dir: &Path, version: &Path, stamp: &str, played: bool) -> Result<()> {
    let _guard = profile::edit_lock(dir)?;
    let mut data = metadata(dir)?;
    let record = fs::read(version.join("version.json")).ok().and_then(|b| serde_json::from_slice::<Value>(&b).ok());
    let name = record
        .as_ref()
        .and_then(|r| r["id"].as_str())
        .or_else(|| version.file_name().and_then(|s| s.to_str()))
        .unwrap_or_default();
    data["build"] = json!({"version":name,"stamp":stamp});
    // A launcher may still cancel installation after a successful build.
    // Leave its selection alone until registration or an actual start.
    if played {
        data["version"] = json!(name);
        data["played"] = json!(sources::now());
    }
    write_json(dir, &data)
}

/// Options taking a value. The outer CLI skips their values while extracting profile and output flags.
pub const OPTIONS: &[&str] = &[
    "--name",
    "--icon",
    "--id",
    "--version",
    "--description",
    "--long-description",
    "--summary",
    "--longshot",
    "--out",
    "--pack",
    "--sha256",
    "--keep",
    "--start-slot",
    "--tag",
    "--source",
    "--version-info",
    "--versions",
    "--mod-dir",
    "--author",
    "--license",
    "--screenshot",
    "--source-code",
];

pub(crate) fn run(command: &str, args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse(
        command,
        args,
        &["--check-index", "--presets", "--from-profile", "--with-saves", "--yes", "--copy", "--refresh"],
        OPTIONS,
    )?;
    let verb = if command == "modpack" { a.plain.first().map(String::as_str).unwrap_or("list") } else { command };
    let words = &a.plain[usize::from(command == "modpack" && !a.plain.is_empty())..];
    let arg =
        || words.first().map(String::as_str).ok_or_else(|| Error::Usage(format!("{verb} needs a file, id or folder")));
    let dir = profile::dir_of(cx)?;
    let pack = || resolve(&dir, arg()?);
    let data = match verb {
        "version-info" => versions::current(cx, a.value("--version")),
        "fits" => versions::fits(cx, &dir, &a, words)?,
        "check" => {
            let p = disk::file(Path::new(arg()?), a.has("--check-index"))?;
            let unchecked = versions::check(cx, &p, &a)?;
            let mut v = p.summary();
            if !unchecked.is_empty() {
                v["unchecked"] = json!(unchecked);
            }
            v
        }
        "search" | "show" => catalog::search(cx, &a, words, verb == "show")?,
        "list" => catalog::list(cx, &dir, &a, out)?,
        "new" | "duplicate" => {
            let src = if verb == "duplicate" {
                Some(pack()?)
            } else if a.has("--from-profile") {
                Some(dir.clone())
            } else {
                None
            };
            disk::new(&dir, src.as_deref(), &a)?
        }
        "export" => disk::export(cx, &pack()?, &a, out)?,
        "remove" => {
            if !a.has("--yes") {
                return Err(Error::Usage("remove needs --yes (also removes the pack's saves)".into()));
            }
            let _guard = disk::lock(&dir)?;
            disk::remove(&pack()?)?;
            json!({"removed":arg()?})
        }
        "set" | "reset" => {
            let folder = pack()?;
            // (GameBanana's files fetched before the locks: see merge::prefetch)
            let prefetched = match (verb == "reset").then(|| disk::release(&folder)) {
                Some(Ok(p)) => merge::prefetch(cx, &dir, &folder, &p, &a, verb),
                _ => merge::Prefetched::default(),
            };
            let _guard = disk::lock(&dir)?;
            let _save = disk::saves_lock(&folder)?;
            if verb == "reset" {
                let p = disk::release(&folder)?;
                merge::apply(cx, &dir, &folder, &p, &a, merge::Op { verb, source: "", prefetched })?
            } else {
                let _edit = profile::edit_lock(&folder)?;
                let mut data = metadata(&folder)?;
                if let Some(v) = a.value("--version") {
                    data["version"] = json!(v);
                }
                if let Some(v) = a.value("--start-slot") {
                    if v.is_empty() {
                        data.as_object_mut().unwrap().remove("start_slot");
                    } else if v
                        .strip_prefix("slot_")
                        .is_some_and(|s| s.len() == 2 && s.bytes().all(|b| b.is_ascii_digit()))
                    {
                        data["start_slot"] = json!(v);
                    } else {
                        return Err(failed("invalid start slot"));
                    }
                }
                write_json(&folder, &data)?;
                installed(&folder)?
            }
        }
        "install" | "update" | "plan" => {
            let catalog::Download { pack: p, source, withdrawn, withdrawn_mods } = catalog::obtain(cx, arg()?, &a)?;
            if a.value("--sha256").is_some_and(|s| s != p.hash) {
                return Err(failed("the pack changed since review"));
            }
            let choose = || -> Result<(Vec<PathBuf>, PathBuf)> {
                let matches = disk::matching(&dir, &p.manifest.id)?;
                let folder = if let Some(name) = a.value("--pack") {
                    if verb == "install" {
                        return Err(failed("use update to change a pack"));
                    }
                    resolve(&dir, name)?
                } else if verb != "install"
                    && matches.len() == 1
                    && !a.has("--copy")
                    && (verb == "update"
                        || metadata(&matches[0])?["origin"]["version"].as_str().and_then(versions::number)
                            < versions::number(&p.manifest.version))
                {
                    matches[0].clone()
                } else {
                    if verb == "update" || verb == "install" && !matches.is_empty() && !a.has("--copy") {
                        return Err(failed("choose update --pack FOLDER or install --copy"));
                    }
                    disk::available(&dir, &p.manifest.id.replace('/', "."))?
                };
                Ok((matches, folder))
            };
            // (GameBanana's files fetched before the locks, into the folder chosen as it is now: see merge::prefetch)
            let prefetched = match (verb != "plan").then(choose) {
                Some(Ok((_, folder))) => merge::prefetch(cx, &dir, &folder, &p, &a, verb),
                _ => merge::Prefetched::default(),
            };
            let _guard = if verb == "plan" { None } else { Some(disk::lock(&dir)?) };
            let (matches, folder) = choose()?;
            let _save = if verb == "update" { Some(disk::saves_lock(&folder)?) } else { None };
            let mut result = merge::apply(cx, &dir, &folder, &p, &a, merge::Op { verb, source: &source, prefetched })?;
            result["withdrawn"] = json!(withdrawn);
            if let Some(ids) = result["withdrawn_mods"].as_array_mut() {
                for id in withdrawn_mods {
                    if !ids.iter().any(|v| v == &id) {
                        ids.push(json!(id));
                    }
                }
            }
            result["existing"] = json!(matches.iter().filter_map(|p| p.file_name()?.to_str()).collect::<Vec<_>>());
            result
        }
        _ => return Err(Error::Usage(format!("unknown modpack command {verb}"))),
    };
    if cx.output == OutputMode::Text {
        out.line(serde_json::to_string_pretty(&data).map_err(failed)?);
    }
    out.result(data);
    Ok(())
}

#[cfg(test)]
mod tests;
