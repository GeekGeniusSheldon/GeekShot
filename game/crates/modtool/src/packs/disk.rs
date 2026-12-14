//! Changes are staged beside a pack. Updating replaces only release-owned files and the list.
use super::*;
use build_core::lock::{ProfileLock, SaveLock};
use content::archive::Archive;
use std::collections::BTreeMap;

pub(super) fn lock(profile: &Path) -> Result<ProfileLock> {
    ProfileLock::take(profile).map_err(failed)?.ok_or_else(|| failed("profile in use"))
}
/// A pack's saves held; a pack removed since it was found is refused, its folder not made again.
pub(super) fn saves_lock(dir: &Path) -> Result<SaveLock> {
    SaveLock::take_existing(dir).map_err(failed)?.ok_or_else(|| failed("saves in use"))
}
pub(super) fn metadata(dir: &Path) -> Result<Value> {
    let data: Value = serde_json::from_slice(&read(&dir.join("modpack.json"))?).map_err(failed)?;
    if data["v"] != 1 || data["name"].as_str().is_none_or(|s| s.trim().is_empty()) {
        return Err(failed("invalid modpack.json"));
    }
    Ok(data)
}
pub(super) fn write_json(dir: &Path, data: &Value) -> Result<()> {
    fsx::write_atomic(&dir.join("modpack.json"), &serde_json::to_vec_pretty(data).map_err(failed)?).map_err(failed)
}
pub(super) fn file(path: &Path, index: bool) -> Result<Package> {
    Package::open(&Archive::open(path, Some(&format::limits(index))).map_err(failed)?, index)
}
pub(super) fn folders(dir: &Path) -> Result<Vec<PathBuf>> {
    let root = dir.join("modpacks");
    if !root.try_exists().map_err(failed)? {
        return Ok(Vec::new());
    }
    if !root.symlink_metadata().map_err(failed)?.is_dir() {
        return Err(failed("invalid modpacks folder"));
    }
    let mut folders = Vec::new();
    for entry in fs::read_dir(root).map_err(failed)? {
        let e = entry.map_err(failed)?;
        if !e.file_name().to_string_lossy().starts_with('.')
            && e.file_type().map_err(failed)?.is_dir()
            && e.path().join("modpack.json").is_file()
        {
            folders.push(e.path());
        }
    }
    folders.sort();
    Ok(folders)
}
pub(super) fn matching(dir: &Path, id: &str) -> Result<Vec<PathBuf>> {
    let mut out = Vec::new();
    for f in folders(dir)? {
        if metadata(&f)?["origin"]["id"] == id {
            out.push(f);
        }
    }
    Ok(out)
}
pub(super) fn available(dir: &Path, slug: &str) -> Result<PathBuf> {
    let root = dir.join("modpacks");
    if root.is_symlink() || slug.contains(['/', '\\']) || content::archive::check_file_name(slug).is_err() {
        return Err(failed("invalid pack name"));
    }
    for n in 1..=10000 {
        let f = root.join(if n == 1 { slug.to_owned() } else { format!("{slug}-{n}") });
        if !f.try_exists().map_err(failed)? && !f.is_symlink() {
            return Ok(f);
        }
    }
    Err(failed("too many packs"))
}

pub(super) fn walk(dir: &Path, root: &Path, visit: &mut dyn FnMut(&Path, u64) -> Result<()>) -> Result<()> {
    if !dir.symlink_metadata().map_err(failed)?.is_dir() {
        return Err(failed(format!("expected a folder: {}", dir.display())));
    }
    for entry in fs::read_dir(dir).map_err(failed)? {
        let e = entry.map_err(failed)?;
        let p = e.path();
        let t = e.file_type().map_err(failed)?;
        if t.is_dir() {
            walk(&p, root, visit)?;
        } else if t.is_file() {
            visit(p.strip_prefix(root).map_err(failed)?, e.metadata().map_err(failed)?.len())?;
        } else {
            return Err(failed(format!("cannot copy a link: {}", p.display())));
        }
    }
    Ok(())
}

pub(super) fn copy(src: &Path, dest: &Path) -> Result<()> {
    if !src.try_exists().map_err(failed)? {
        return Ok(());
    }
    walk(src, src, &mut |p, _| {
        let to = dest.join(p);
        fs::create_dir_all(to.parent().unwrap()).map_err(failed)?;
        fs::copy(src.join(p), to).map_err(failed)?;
        Ok(())
    })
}
pub(super) fn release(dir: &Path) -> Result<Package> {
    let root = dir.join("release");
    let mut files = BTreeMap::new();
    walk(&root, &root, &mut |p, _| {
        files.insert(p.to_string_lossy().replace('\\', "/"), read(&root.join(p))?);
        Ok(())
    })?;
    let pack = Package::check(files, false)?;
    if metadata(dir)?["origin"]["sha256"] != pack.hash {
        return Err(failed("installed release has changed"));
    }
    Ok(pack)
}

pub(super) fn installed(dir: &Path) -> Result<Value> {
    let mut d = metadata(dir)?;
    let profile = Profile::read(dir)?;
    d["folder"] = json!(dir.file_name().and_then(|s| s.to_str()));
    d["mods"] = profile.summary();
    let icon = if dir.join("icon.png").is_file() { dir.join("icon.png") } else { dir.join("release/icon.png") };
    if icon.is_file() {
        d["icon"] = json!(icon);
    }
    let mut size = 0;
    let mut saves = 0;
    walk(dir, dir, &mut |path, n| {
        size += n;
        if path.starts_with("saves/save")
            && path.ends_with("progress.sav")
            && !path.ancestors().any(|p| {
                p.ends_with("save-work") && p.ancestors().nth(2).is_some_and(|root| root.ends_with(".profiles"))
            })
        {
            saves += 1;
        }
        Ok(())
    })?;
    d["saves"] = json!(saves);
    d["size"] = json!(size);
    d["withdrawn"] = json!(false);
    d["withdrawn_mods"] = json!([]);
    if d.get("origin").is_some() {
        let original = Manifest::parse(&read(&dir.join("release/modpack.toml"))?, false)?;
        d["summary"] = json!(original.summary);
        d["description"] = json!(original.description);
        d["longshot"] = json!(original.longshot);
        d["customised"] = json!(
            profile.mods().len() != original.mods.len()
                || profile
                    .mods()
                    .iter()
                    .zip(&original.mods)
                    .any(|(e, m)| e.id() != m.id || e.on() != m.on || e.pin() != Some(m.pin()))
        );
    }
    Ok(d)
}

pub(super) fn remove(dir: &Path) -> Result<()> {
    let held = SaveLock::take_for_removal(dir).map_err(failed)?.ok_or_else(|| failed("saves in use"))?;
    let edit = profile::edit_lock(dir)?;
    // Windows moves no folder with a file open in it, whatever that file's sharing (ERROR_ACCESS_DENIED), and both
    // held locks are files in this one: their names go first, their handles (both opened sharing delete) staying open
    // and locked. A pack editor already waiting on the edit lock finds no lock at the old path once it wins
    // (take_existing's same_lock check). A writer that takes a new lock in between and still holds it keeps the move
    // below from going through: nothing is removed.
    #[cfg(windows)]
    for lock in [build_core::lock::SAVE_FILE, profile::LOCK_FILE] {
        fs::remove_file(dir.join(lock)).map_err(failed)?;
    }
    let gone = fsx::temporary(&dir.with_file_name(".removed"));
    fs::rename(dir, &gone).map_err(failed)?;
    // Neither writer can find the renamed pack at its old path. Release both
    // handles before cleanup, with the parent profile still locked.
    drop(edit);
    drop(held);
    fs::remove_dir_all(&gone).map_err(|e| Error::io(&gone, e))
}

/// On an edit the save tree never moves, and the edit and transfer locks stay on their files.
pub(super) fn stage(dir: &Path, replace: &[&str], write: impl FnOnce(&Path) -> Result<()>) -> Result<()> {
    let tmp = fsx::temporary(&dir.with_file_name(".install"));
    fs::create_dir_all(tmp.parent().unwrap()).map_err(failed)?;
    fs::create_dir(&tmp).map_err(failed)?;
    let result = (|| {
        write(&tmp)?;
        if replace.is_empty() {
            for p in ["settings", "saves", "mods", "modstore"] {
                fs::create_dir_all(tmp.join(p)).map_err(failed)?;
            }
            return fs::rename(&tmp, dir).map_err(failed);
        }
        let old = tmp.join(".old");
        fs::create_dir(&old).map_err(failed)?;
        let mut changes = Vec::new();
        for name in replace {
            let target = dir.join(name);
            let previous = old.join(name);
            let staged = tmp.join(name);
            let swap = (|| -> std::io::Result<()> {
                if target.try_exists()? {
                    fs::create_dir_all(previous.parent().unwrap())?;
                    fs::rename(&target, &previous)?;
                }
                changes.push((target.clone(), previous, staged.clone()));
                if staged.try_exists()? {
                    fs::rename(&staged, &target)?;
                }
                Ok(())
            })();
            if let Err(e) = swap {
                for (live, backup, staged) in changes.into_iter().rev() {
                    if live.exists() && fs::rename(&live, staged).is_err()
                        || backup.exists() && fs::rename(&backup, &live).is_err()
                    {
                        return Err(failed(format!(
                            "could not restore {}: original files kept at {}",
                            live.display(),
                            old.display()
                        )));
                    }
                }
                fs::remove_dir_all(&old).map_err(failed)?;
                return Err(failed(e));
            }
        }
        Ok(())
    })();
    if result.is_ok() || !tmp.join(".old").exists() {
        let _ = fs::remove_dir_all(tmp);
    }
    result
}

fn settings(path: &Path) -> Result<toml::Table> {
    if !path.try_exists().map_err(failed)? {
        return Ok(toml::Table::new());
    }
    toml::from_slice(&read(path)?).map_err(failed)
}
/// Reset replaces mods/. Keep a recoverable copy if it holds anything outside the release.
pub(super) fn reset_backup(folder: &Path, p: &Package) -> Result<Option<String>> {
    let mods = folder.join("mods");
    if !mods.try_exists().map_err(failed)? {
        return Ok(None);
    }
    let mut changed = false;
    walk(&mods, folder, &mut |path, size| {
        let rel = path.to_string_lossy().replace('\\', "/");
        changed |= match p.files.get(&rel) {
            Some(bytes) if bytes.len() as u64 == size => read(&folder.join(path))? != *bytes,
            _ => true,
        };
        Ok(())
    })?;
    if !changed {
        return Ok(None);
    }
    (1..=10000)
        .map(|n| format!("before-reset-{n}"))
        .find(|name| folder.join(name).symlink_metadata().is_err_and(|e| e.kind() == std::io::ErrorKind::NotFound))
        .map(Some)
        .ok_or_else(|| failed("too many reset backups"))
}

/// Include just the settings files in the same rename/rollback as the reset. Game saves and ordinary
/// mod storage stay in place, including the slot's other data and backups of unreadable files.
pub(super) fn reset_settings(folder: &Path) -> Result<Vec<String>> {
    let mut files = Vec::new();
    for sub in ["modstore/global", "modstore/profile/default", "saves/modstore/save"] {
        let mut root = folder.to_path_buf();
        for part in sub.split('/') {
            root.push(part);
            if root.is_symlink() {
                return Err(failed(format!("cannot reset through a link: {}", root.display())));
            }
        }
        if root.try_exists().map_err(failed)? {
            walk(&root, folder, &mut |file, _| {
                if file.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.ends_with("+settings.json")) {
                    files.push(file.to_str().ok_or_else(|| failed("invalid setting path"))?.to_owned());
                }
                Ok(())
            })?;
        }
    }
    Ok(files)
}

pub(super) fn new(dir: &Path, src: Option<&Path>, a: &Args) -> Result<Value> {
    let name = required(a, "--name")?.trim();
    if name.is_empty() {
        return Err(failed("choose a name"));
    }
    let slug = name
        .split(|c: char| !c.is_ascii_alphanumeric())
        .filter(|s| !s.is_empty())
        .collect::<Vec<_>>()
        .join("-")
        .to_ascii_lowercase();
    let slug = slug.get(..80).unwrap_or(&slug);
    let _lock = lock(dir)?;
    let dest = available(dir, &format!("local.{}", if slug.is_empty() { "pack" } else { slug }))?;
    let _guard = src.map(profile::edit_lock).transpose()?;
    let _save = src.filter(|s| *s != dir && a.has("--with-saves")).map(saves_lock).transpose()?;
    stage(&dest, &[], |stage| {
        let mut data = json!({"v":1,"name":name});
        if let Ok(p) = read(&dir.join("profile.json"))
            && let Ok(p) = serde_json::from_slice::<Value>(&p)
            && p["version"].is_string()
        {
            data["version"] = p["version"].clone();
        }
        let mut list = json!({"v":1,"mods":[]});
        if let Some(src) = src {
            let profile = Profile::read(src)?;
            list["mods"] = profile.summary();
            copy(&src.join("mods"), &stage.join("mods"))?;
            let mut values = settings(&src.join("settings/settings.toml"))?;
            if src == dir {
                let ids = profile.mods().iter().map(Entry::id).filter(|id| format::valid_id(id));
                crate::cmd::state::copy_profile_settings(src, stage, ids)?;
            } else {
                data = metadata(src)?;
                data["name"] = json!(name);
                data.as_object_mut().unwrap().remove("played");
                copy(&src.join("release"), &stage.join("release"))?;
                copy(&src.join("modstore"), &stage.join("modstore"))?;
                if src.join("icon.png").is_file() {
                    fs::copy(src.join("icon.png"), stage.join("icon.png")).map_err(failed)?;
                }
                if a.has("--with-saves") {
                    copy(&src.join("saves"), &stage.join("saves"))?;
                } else {
                    data.as_object_mut().unwrap().remove("start_slot");
                    data.as_object_mut().unwrap().remove("save_names");
                }
            }
            values.retain(|id, _| profile.entry(id).is_some() && format::valid_id(id));
            fsx::write_atomic(
                &stage.join("settings/settings.toml"),
                toml::to_string(&values).map_err(failed)?.as_bytes(),
            )
            .map_err(failed)?;
        }
        if let Some(icon) = a.value("--icon") {
            let bytes = read(Path::new(icon))?;
            let (kind, w, h) = api::manifest::listing::check_picture(&bytes).map_err(failed)?;
            if kind != "png" || w != h {
                return Err(failed("choose a square PNG"));
            }
            fs::write(stage.join("icon.png"), bytes).map_err(failed)?;
        }
        fs::write(stage.join("profile.json"), list.to_string()).map_err(failed)?;
        write_json(stage, &data)
    })?;
    installed(&dest)
}

pub(super) fn export(cx: &BuilderCx<'_>, dir: &Path, a: &Args, out: &mut Out) -> Result<Value> {
    let _guard = profile::edit_lock(dir)?;
    let profile = Profile::read(dir)?;
    let mut files = BTreeMap::new();
    let mut mods = Vec::new();
    let mut manifests = Vec::new();
    let sources = sources::Place::new(&cx.cache_dir).read()?;
    for e in profile.mods().iter().filter(|e| !e.id().starts_with("system/")) {
        let f = profile::files_of(cx, dir, e)?;
        let m = profile::manifest_of(&f)?;
        if m.id != e.id() {
            return Err(failed(format!("{}: manifest id changed", e.id())));
        }
        let mut row = Member {
            id: m.id.clone(),
            version: m.version.to_string(),
            sha256: f.files().hash().to_owned(),
            on: e.on(),
            bundled: None,
            repo: None,
            key: None,
            gamebanana: None,
        };
        let origin = crate::gamebanana::Origin::of_entry(e);
        match (e.pin(), origin) {
            // (a mod from GameBanana is pinned there, by its file and content hash, not bundled)
            (Some(Pin::Manual { .. }), Some(o)) => {
                // (only while its files are the ones checked to come from that file: changed since, a player who
                // installs the pack could not get them from GameBanana)
                if o.sha256 != row.sha256 {
                    return Err(failed(format!(
                        "{}: its files are not GameBanana's file {} of mod {} as installed (changed since, or never \
                         checked): install that file again, or add the mod from its folder to bundle it",
                        row.id, o.file, o.mod_id
                    )));
                }
                row.gamebanana = Some(format::GamebananaPin { mod_id: o.mod_id, file: o.file, name: o.named });
            }
            (Some(Pin::Manual { path }), None) => {
                let from = dir.join(path);
                let name = format!("mods/{}_{}.lsmod", m.id.replace('/', "."), m.version);
                let bytes = if from.is_dir() { crate::cmd::pack::make(&from, out)?.bytes } else { read(&from)? };
                files.insert(name.clone(), bytes);
                row.bundled = Some(name);
            }
            (Some(Pin::Source { version, hash }), _) => {
                if version != row.version || hash != row.sha256 {
                    return Err(failed("mod does not match pin"));
                }
                let url = f.source_url().ok_or_else(|| failed("missing mod source"))?;
                if sources::built_in_key(url, None).is_none() {
                    row.repo = Some(url.to_owned());
                    row.key = sources.sources.iter().find(|s| s.url == url).and_then(|s| s.key.clone());
                }
            }
            (None, _) => return Err(failed("entry has no pin")),
        }
        mods.push(row);
        manifests.push(m);
    }
    if let Some(path) = a.value("--long-description") {
        let markdown = read(Path::new(path))?;
        api::manifest::listing::check_long_description(&markdown).map_err(failed)?;
        files.insert("README.md".into(), markdown);
    }
    let mut screenshots = Vec::new();
    for (i, path) in a.values("--screenshot").enumerate() {
        let bytes = read(Path::new(path))?;
        let (kind, _, _) = api::manifest::listing::check_picture(&bytes).map_err(failed)?;
        let name = format!("media/{}.{kind}", i + 1);
        files.insert(name.clone(), bytes);
        screenshots.push(name);
    }
    if a.has("--presets") {
        let mut values = settings(&dir.join("release/settings.toml"))?;
        for (id, t) in settings(&dir.join("settings/settings.toml"))? {
            let table = values
                .entry(id)
                .or_insert_with(|| toml::Value::Table(toml::Table::new()))
                .as_table_mut()
                .ok_or_else(|| failed("bad presets"))?;
            table.extend(t.as_table().ok_or_else(|| failed("expected a table"))?.clone());
        }
        let values = crate::cmd::state::pack_presets(dir, &manifests, values)?;
        files.insert("settings.toml".into(), toml::to_string(&values).map_err(failed)?.into_bytes());
    }
    let d = metadata(dir)?;
    if let Some(icon) = a
        .value("--icon")
        .map(PathBuf::from)
        .or_else(|| [dir.join("icon.png"), dir.join("release/icon.png")].into_iter().find(|p| p.is_file()))
    {
        files.insert("icon.png".into(), read(&icon)?);
    }
    let m = Manifest {
        v: 1,
        id: required(a, "--id")?.to_owned(),
        name: a.value("--name").unwrap_or_else(|| d["name"].as_str().unwrap()).trim().to_owned(),
        version: required(a, "--version")?.to_owned(),
        summary: a.value("--summary").unwrap_or_default().into(),
        description: a.value("--description").unwrap_or_default().into(),
        authors: a.values("--author").map(str::to_owned).collect(),
        license: a.value("--license").map(str::to_owned),
        source_code: a.value("--source-code").map(str::to_owned),
        longshot: a.value("--longshot").unwrap_or(">= 0.0.0").into(),
        tags: a.values("--tag").map(str::to_owned).collect(),
        icon: files.contains_key("icon.png").then(|| "icon.png".to_owned()),
        screenshots,
        mods,
    };
    files.insert("modpack.toml".into(), toml::to_string(&m).map_err(failed)?.into_bytes());
    let zip = crate::zip::make(files.iter().map(|(n, b)| (n.as_str(), b.as_slice()))).map_err(failed)?;
    let p = Package::open(
        &Archive::open_memory(zip.clone(), Some(&format::limits(a.has("--check-index")))).map_err(failed)?,
        a.has("--check-index"),
    )?;
    for m in &manifests {
        p.validate_member(m)?;
    }
    versions::validate(cx, &p.manifest, &manifests, a)?;
    let target = Path::new(required(a, "--out")?);
    fsx::write_atomic(target, &zip).map_err(failed)?;
    let mut result = p.summary();
    result["file"] = json!(target);
    result["publishable"] = json!(p.manifest.mods.iter().all(|m| m.bundled.is_none() && m.repo.is_none()));
    Ok(result)
}
