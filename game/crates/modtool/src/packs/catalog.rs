//! Separate signed indexes keep pre-pack builders able to read every mod source.
use super::*;
use crate::net::Watch;
use serde::{Deserialize, Serialize};
use sources::{Place, Source};

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Index {
    v: u32,
    name: String,
    key: String,
    packs: Vec<Listing>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Listing {
    id: String,
    name: String,
    summary: String,
    description: String,
    #[serde(default)]
    tags: Vec<String>,
    icon: Option<String>,
    #[serde(default)]
    screenshots: Vec<String>,
    updated: Option<String>,
    releases: Vec<Release>,
}
#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Release {
    version: String,
    sha256: String,
    size: u64,
    longshot: String,
    mods: Vec<Member>,
    #[serde(default)]
    files: Vec<repo::FileRef>,
    git: Option<repo::GitPin>,
    #[serde(default)]
    withdrawn: bool,
    #[serde(default)]
    withdrawn_mods: Vec<String>,
}

pub(super) fn verified(bytes: &[u8], sig: &[u8], key: &str) -> Result<Vec<Listing>> {
    repo::verify(bytes, sig, key).map_err(failed)?;
    let mut index: Index = serde_json::from_slice(bytes).map_err(failed)?;
    if index.v != 1 || index.key != key || index.name.is_empty() {
        return Err(failed("wrong pack index format or key"));
    }
    let mut ids = std::collections::BTreeSet::new();
    for p in &mut index.packs {
        if p.icon.iter().chain(&p.screenshots).any(|u| !net::https_ok(u)) {
            return Err(failed("invalid pack picture URL"));
        }
        if !format::valid_id(&p.id) || !ids.insert(&p.id) || p.releases.is_empty() {
            return Err(failed("invalid or repeated pack id"));
        }
        let mut versions = std::collections::BTreeSet::new();
        for r in &p.releases {
            if !repo::version_ok(&r.version)
                || !versions.insert(&r.version)
                || !repo::hash_ok(&r.sha256)
                || r.size > format::LIMIT
                || r.files.is_empty() == r.git.is_none()
                || r.files.iter().any(|f| !net::https_ok(&f.url))
                || r.git.as_ref().is_some_and(|g| {
                    !net::git_url_ok(&g.url)
                        || !repo::commit_ok(&g.commit)
                        || g.path.as_deref().is_some_and(|p| !repo::sub_path_ok(p))
                })
            {
                return Err(failed(format!("invalid release for {}", p.id)));
            }
            format::range(&r.longshot)?;
            let mut members = std::collections::BTreeSet::new();
            for m in &r.mods {
                m.check(true)?;
                if !members.insert(&m.id) {
                    return Err(failed("duplicate index pin"));
                }
            }
            if r.withdrawn_mods.iter().any(|id| !members.contains(id)) {
                return Err(failed("unknown withdrawn mod in pack"));
            }
        }
        p.releases.sort_by_key(|r| std::cmp::Reverse(versions::number(&r.version)));
    }
    Ok(index.packs)
}

fn indexes(
    cx: &BuilderCx<'_>,
    refresh: bool,
    write: bool,
    only: Option<&str>,
    mut notes: Option<&mut Out>,
) -> Result<Vec<(String, Listing)>> {
    let place = Place::new(&cx.cache_dir);
    let mut result = Vec::new();
    for source in place.read()?.sources {
        let trusted = sources::built_in_key(&source.url, source.path.as_deref()).or_else(|| source.key.clone());
        let Some(key) = trusted.as_deref() else { continue };
        let Some(base) = source.url.strip_suffix(repo::INDEX) else { continue };
        if only.is_some_and(|u| u != source.url) {
            continue;
        }
        let file = place.dir_of(&source).join("packs.cache");
        let mut cached = fs::read(&file).ok().and_then(|b| {
            let (sig, data) = b.split_at_checked(repo::SIG_MAX as usize)?;
            verified(data, sig.trim_ascii_end(), key).ok()
        });
        if refresh || cached.is_none() && !write {
            let net = net::system(cx);
            let u = format!("{base}longshot-packs.json");
            let watch = Watch::none();
            // The companion is optional. A failed refresh cannot hide local packs or discard a
            // previously verified catalogue. Never use unsigned bytes, even just for listing.
            let fetch = || -> Result<Option<Vec<Listing>>> {
                let bytes = match net.get(&u, repo::INDEX_MAX, &watch) {
                    Ok(bytes) => bytes,
                    Err(_) if notes.is_none() => return Ok(None),
                    Err(e) => return Err(failed(e)),
                };
                let mut sig = net.get(&format!("{u}.sig"), repo::SIG_MAX, &watch).map_err(failed)?;
                let packs = verified(&bytes, &sig, key)?;
                if write {
                    sig.resize(repo::SIG_MAX as usize, b' ');
                    sig.extend(bytes);
                    fsx::write_atomic(&file, &sig).map_err(failed)?;
                }
                Ok(Some(packs))
            };
            match fetch() {
                Ok(Some(packs)) => cached = Some(packs),
                Ok(None) => (),
                Err(e) => match notes.as_deref_mut() {
                    Some(out) => out.line(format!("Could not refresh {u}: {e}")),
                    None => return Err(e),
                },
            }
        }
        for p in cached.unwrap_or_default() {
            result.push((source.url.clone(), p));
        }
    }
    Ok(result)
}

pub(super) fn source(cx: &BuilderCx<'_>, pin: &Member) -> Result<Option<Source>> {
    let defaults = sources::defaults();
    let url =
        pin.repo.as_deref().or_else(|| defaults.first().map(|s| s.url)).ok_or_else(|| failed("no default source"))?;
    Ok(Place::new(&cx.cache_dir)
        .read()?
        .sources
        .into_iter()
        .find(|s| s.url == url && (pin.repo.is_none() || pin.key == s.key)))
}

pub(super) fn release(cx: &BuilderCx<'_>, s: &Source, pin: &Member) -> Option<repo::Release> {
    Place::new(&cx.cache_dir)
        .listing(s)
        .mods
        .into_iter()
        .find(|m| m.id == pin.id)?
        .releases
        .into_iter()
        .find(|r| r.version == pin.version && r.sha256 == pin.sha256)
}

/// Use a fresh signed listing for a preview on a PC that has never fetched this source.
/// No cache file or source preference is written by plan.
pub(super) fn preview(cx: &BuilderCx<'_>, s: &Source) -> Result<Vec<repo::RepoMod>> {
    let net = net::system(cx);
    let watch = Watch::none();
    let key = sources::built_in_key(&s.url, s.path.as_deref())
        .or_else(|| s.key.clone())
        .ok_or_else(|| failed("missing accepted source key"))?;
    let bytes = net.get(&s.url, repo::INDEX_MAX, &watch).map_err(failed)?;
    let sig = net.get(&format!("{}.sig", s.url), repo::SIG_MAX, &watch).map_err(failed)?;
    repo::verify(&bytes, &sig, &key).map_err(failed)?;
    let index = repo::parse(&bytes).map_err(failed)?;
    repo::check_key(&index, &key).map_err(failed)?;
    Ok(index.mods)
}

pub(super) fn search(cx: &BuilderCx<'_>, a: &Args, words: &[String], show: bool) -> Result<Value> {
    let query = words.join(" ").to_lowercase();
    let mut rows = Vec::new();
    let env = service::Env { cx, net: net::system(cx), id: 0, events: &|_| {}, cancelled: &|| false };
    if a.has("--refresh") {
        service::refresh_all(&env)?;
    } else {
        service::fetch_new(&env)?;
    }
    let local = versions::current(cx, None)["version"].as_str().and_then(versions::number);
    for (url, p) in indexes(cx, true, true, a.value("--source"), None)? {
        if show && p.id != query
            || !format!("{} {} {} {}", p.id, p.name, p.summary, p.tags.join(" ")).to_lowercase().contains(&query)
            || a.values("--tag").any(|t| !p.tags.iter().any(|tag| tag == t))
        {
            continue;
        }
        let mut v = json!(p);
        v["source"] = json!(url);
        if let Some(r) = p.releases.iter().find(|r| !r.withdrawn) {
            v["version"] = json!(r.version);
            let mut reason = String::new();
            let range = format::range(&r.longshot)?;
            if local.is_some_and(|n| !range.takes(n)) {
                reason = format!("Needs Longshot {}", r.longshot);
            }
            let mut mods = Vec::new();
            for m in &r.mods {
                let mut member = json!(m);
                if let Some(s) = source(cx, m)?
                    && let Some(release) = release(cx, &s, m)
                {
                    member["permissions"] = json!(release.permissions);
                    member["unsafe"] = json!(crate::tier::is_unsafe(&release));
                    if m.on && repo::fits(&release) == Some(false) {
                        reason = format!("{} needs another API version", m.id);
                    }
                }
                mods.push(member);
            }
            v["mods"] = json!(mods);
            v["fits"] = json!(reason.is_empty());
            v["reason"] = json!(reason);
        } else {
            v["withdrawn"] = json!(true);
        }
        if show {
            return Ok(v);
        }
        rows.push(v);
    }
    if show {
        return Err(failed("pack not found"));
    }
    Ok(json!({"packs":rows}))
}

pub(super) fn list(cx: &BuilderCx<'_>, dir: &Path, a: &Args, out: &mut Out) -> Result<Value> {
    let indexes = indexes(cx, a.has("--refresh"), true, None, Some(out))?;
    let mut rows = Vec::new();
    for folder in disk::folders(dir)? {
        let mut v = installed(&folder)?;
        if let Some((_, p)) = indexes.iter().find(|(url, p)| v["origin"]["source"] == *url && v["origin"]["id"] == p.id)
        {
            if let Some(r) = p.releases.iter().find(|r| v["origin"]["sha256"] == r.sha256) {
                v["withdrawn"] = json!(r.withdrawn);
                v["withdrawn_mods"] = json!(r.withdrawn_mods);
            }
            if let Some(r) = p.releases.iter().find(|r| !r.withdrawn)
                && versions::number(&r.version) > v["origin"]["version"].as_str().and_then(versions::number)
            {
                v["update"] = json!(r.version);
            }
        }
        if v["origin"]["source"] == "file" {
            let m = Manifest::parse(&read(&folder.join("release/modpack.toml"))?, false)?;
            let mut withdrawn = Vec::new();
            for pin in &m.mods {
                if pin.manual().is_none()
                    && let Some(s) = source(cx, pin)?
                    && release(cx, &s, pin).is_some_and(|r| r.withdrawn)
                {
                    withdrawn.push(&pin.id);
                }
            }
            v["withdrawn_mods"] = json!(withdrawn);
        }
        rows.push(v);
    }
    Ok(json!({"packs":rows}))
}

fn download(cx: &BuilderCx<'_>, r: &Release) -> Result<Package> {
    let net = net::system(cx);
    let watch = Watch::none();
    for f in &r.files {
        if let Ok(b) = net.get(&f.url, format::LIMIT + (1 << 20), &watch)
            && let Ok(a) = content::archive::Archive::open_memory(b, None)
            && let Ok(p) = Package::open(&a, true)
            && p.hash == r.sha256
        {
            return Ok(p);
        }
    }
    if let Some(g) = &r.git {
        let scratch = crate::download::ScratchDir::new(Place::new(&cx.cache_dir).scratch())?;
        // Try the host's archive before requiring git. Check both against the signed content hash.
        if let Some(url) = crate::archive::url(&g.url, &g.commit)
            && let Ok(bytes) = net.get(&url, format::LIMIT + (1 << 20), &watch)
            && let Ok(files) = crate::archive::read_bounded(
                bytes.as_slice(),
                g.path.as_deref(),
                &scratch.path().join("archive"),
                &|| false,
                crate::archive::Bounds { mod_max: format::LIMIT, unpacked_max: format::LIMIT * 4, free: None },
            )
            && let Ok(files) = files.into_iter().map(|(rel, path)| Ok((rel, read(&path)?))).collect::<Result<_>>()
            && let Ok(pack) = Package::check(files, true)
            && pack.hash == r.sha256
        {
            return Ok(pack);
        }
        let checkout = scratch.path().join("pack");
        let got = net.git_fetch(&g.url, &g.commit, &checkout, &watch).map_err(failed)?;
        if !got.eq_ignore_ascii_case(&g.commit) {
            return Err(failed("different git commit"));
        }
        let mut root = checkout;
        if let Some(path) = &g.path {
            for part in path.split('/') {
                root.push(part);
                if !root.symlink_metadata().map_err(failed)?.is_dir() {
                    return Err(failed("invalid pack subdirectory"));
                }
            }
        }
        let mut files = std::collections::BTreeMap::new();
        let mut budget = format::LIMIT;
        for f in crate::files::shipped(&root)? {
            content::archive::check_file_name(&f.rel).map_err(failed)?;
            budget = budget
                .checked_sub(fs::metadata(&f.path).map_err(failed)?.len())
                .ok_or_else(|| failed("pack size limit exceeded"))?;
            files.insert(f.rel, read(&f.path)?);
        }
        return Package::check(files, true);
    }
    Err(failed("no download matched the signed pack hash"))
}

pub(super) struct Download {
    pub pack: Package,
    pub source: String,
    pub withdrawn: bool,
    pub withdrawn_mods: Vec<String>,
}

pub(super) fn obtain(cx: &BuilderCx<'_>, arg: &str, a: &Args) -> Result<Download> {
    if Path::new(arg).is_file() || arg.ends_with(".lsmodpack") {
        return Ok(Download {
            pack: disk::file(Path::new(arg), false)?,
            source: "file".into(),
            withdrawn: false,
            withdrawn_mods: Vec::new(),
        });
    }
    let (id, version) = arg.split_once('@').map_or((arg, None), |(i, v)| (i, Some(v)));
    for (url, p) in indexes(cx, true, false, a.value("--source"), None)? {
        if p.id != id {
            continue;
        }
        let r = p
            .releases
            .iter()
            .find(|r| version.map_or(!r.withdrawn, |v| r.version == v))
            .ok_or_else(|| failed("no such pack release"))?;
        let pack = download(cx, r)?;
        let m = &pack.manifest;
        if pack.hash != r.sha256 || m.id != id || m.version != r.version || m.longshot != r.longshot || m.mods != r.mods
        {
            return Err(failed("download differs from the signed index"));
        }
        return Ok(Download { pack, source: url, withdrawn: r.withdrawn, withdrawn_mods: r.withdrawn_mods.clone() });
    }
    Err(failed(format!("no such file or pack: {arg}")))
}
