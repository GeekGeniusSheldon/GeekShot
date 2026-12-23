//! `mod asset <extract|diff|edit|status|to-patch|files|json> [path...] [--mod DIR] [--force] [--patch FILE]`: a
//! mod's changed game files as asset patches (`romfs/<game path>.lspatch`, `content::binpatch`;
//! docs/modding/files.md#asset-patches), made from copies of the player's own game files edited in the mod's
//! `extracted-assets/`.
//!
//! - `extract <path>...`: the game's file, decompressed when it is a `.zs`, written to `extracted-assets/<path>` (its
//!   `.zs` left off) to edit: with the mod's patch of it (or its whole copy) applied, when it has one.
//! - `diff [path...]`: each edited file of `extracted-assets/` (or those named) made the patch `romfs/<path>.lspatch`
//!   against the game's file; a file the same as the game's again has its patch removed.
//! - `edit <path>...`: `extracted-assets/<path>` made again from the game's file and the mod's patch (or whole copy).
//! - `status`: every patch and whole game file in the mod's `romfs/`, whether each patch's original is the player's
//!   game's file, and the extracted files whose edits no patch holds yet.
//! - `to-patch <path>...`: a whole game file the mod ships in `romfs/` made a patch, and the whole file removed.
//! - `files [prefix]`: the game's paths in the RomFS (those under `prefix`), to find a file to extract; no mod needed.
//! - `json <path>`: a BYML file of the game's as JSON (the mod API's reader, at `mod data`'s whole-document limit);
//!   no mod needed.
//!
//! `extract <path> --patch FILE.json` (any number of them, one path) is a preview: the file as `extract` has it, with
//! those typed patches' ops applied too, in order, for working out a patch against the file it changes (its `target` is
//! not read). It is written to `extracted-assets/.preview/<path>`, never over the copy being edited, and each preview
//! writes over the last: `diff` and `status` leave the folder out, so a typed patch's changes are never saved in an
//! asset patch as well (the game would apply them twice). The BYML kinds only (`ops`, `rows`, `placements`, `flags`,
//! `rails`): a text archive's, an event flow's or the sound links' patch is refused. An op that is not applied, or a
//! `"where"` that matches nothing, is an error naming each, and nothing is written.
//!
//! Only files directly in the RomFS are read, not a pack's members (`Pack/Actor/*.pack.zs`'s).
//!
//! A path is the file's path in the RomFS, with or without its `.zs` (`UI/Title.bntx` or `UI/Title.bntx.zs`); a path
//! under `extracted-assets/` or `romfs/` is taken too. The game's files are read where `mod data` reads them.
//!
//! `extracted-assets/` holds the game's data: a `.gitignore` of its own (`*`, which git takes over any rule above it)
//! keeps it out of git, and nothing ships it (`crate::files`). No pristine copy is kept: the original is the player's
//! game, read again each time, so it is never stale after a game update (`status` says so for a patch made from the
//! old file).
//!
//! The result (`--output json`): `{"files": [{"path", "action" | "state", ...}]}`.

use std::ffi::OsString;
use std::path::{Path, PathBuf};

use build_assets::romfs::Romfs;
use build_assets::zs::Decoder;
use content::binpatch;
use content::patch::{Patch, PatchKind, PatchUse};
use serde_json::{Value, json};

use crate::args::Args;
use crate::cx::{BuilderCx, OutputMode};
use crate::error::{Error, Result};
use crate::out::Out;

/// The folder of the copies to edit, in the mod's folder.
pub(crate) const EXTRACTED: &str = "extracted-assets";
/// The `.gitignore` in it that keeps every file of it out of git, itself too.
const IGNORE_ALL: &str =
    "# mod asset's copies of your game's files: never committed or shipped (docs/modding/tools.md#asset)\n*\n";
/// The folder of `extract --patch`'s previews, in `extracted-assets/` (a dot name: no file of the game's, so `diff` and
/// `status` leave it out).
const PREVIEW: &str = ".preview";

/// Runs `mod asset`.
pub(crate) fn run(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("asset", args, &["--force"], &["--mod", "--patch"])?;
    let Some((sub, paths)) = a.plain.split_first() else {
        return Err(Error::Usage(
            "mod asset <extract|diff|edit|status|to-patch|files|json> [path...] [--mod DIR]".into(),
        ));
    };
    // (the options checked against the subcommand before anything is read)
    if a.values("--patch").next().is_some() && sub != "extract" {
        return Err(Error::Usage(format!("mod asset {sub}: --patch is extract's")));
    }
    // (the game's files alone: no mod folder read)
    match sub.as_str() {
        "files" => return files(&Game::open(cx)?, paths, out),
        "json" => return game_json(&Game::open(cx)?, paths, out),
        _ => {}
    }
    let patches = typed_patches(&a)?;
    if !patches.is_empty() && paths.len() > 1 {
        return Err(Error::Usage("mod asset extract --patch: one path, the file the patches change".into()));
    }
    let dir = PathBuf::from(a.value("--mod").unwrap_or("."));
    if !api::manifest::file::has(&dir) && !["romfs", "romfslite", "romfs_ext"].iter().any(|d| dir.join(d).is_dir()) {
        return Err(Error::Failed(format!(
            "{}: not a mod's folder (no mod.toml, no romfs/, romfslite/ or romfs_ext/)",
            dir.display()
        )));
    }
    let need = |what: &str| {
        if paths.is_empty() {
            Err(Error::Usage(format!("mod asset {what} <path>...: the game files' paths in the RomFS")))
        } else {
            Ok(())
        }
    };
    let game = Game::open(cx)?;
    let m = Mod { dir };
    let rows = match sub.as_str() {
        "extract" => {
            need("extract")?;
            m.ignore_extracted()?;
            if patches.is_empty() {
                each(paths, |p| m.extract(&game, p, a.has("--force"), "extracted"))?
            } else {
                each(paths, |p| m.preview(&game, p, a.has("--force"), &patches))?
            }
        }
        "edit" => {
            need("edit")?;
            m.ignore_extracted()?;
            each(paths, |p| m.extract(&game, p, a.has("--force"), "rebuilt"))?
        }
        "diff" => {
            let named: Vec<String> = if paths.is_empty() { m.extracted_files()? } else { paths.to_vec() };
            each(&named, |p| m.diff(&game, p))?
        }
        "to-patch" => {
            need("to-patch")?;
            each(paths, |p| m.to_patch(&game, p))?
        }
        "status" | "list" => {
            a.at_most("asset status", 1)?;
            m.status(&game)?
        }
        other => {
            return Err(Error::Usage(format!(
                "mod asset {other}: the subcommands are extract, diff, edit, status, to-patch, files and json"
            )));
        }
    };
    for r in &rows {
        let path = r["path"].as_str().unwrap_or_default();
        let what = r["action"].as_str().or(r["state"].as_str()).unwrap_or_default();
        let note = r["note"].as_str().map(|n| format!(" ({n})")).unwrap_or_default();
        out.line(format!("{path}: {what}{note}"));
    }
    if rows.is_empty() {
        out.line("nothing to do: no asset patches, whole game files or edited files");
    }
    out.result(json!({"files": rows}));
    Ok(())
}

/// Each path done in turn: every row, or the first error.
fn each(paths: &[String], mut f: impl FnMut(&str) -> Result<Value>) -> Result<Vec<Value>> {
    paths.iter().map(|p| f(p)).collect()
}

/// `files [prefix]`: the game's paths in the RomFS, sorted, those under `prefix` (a folder or a name's start).
fn files(game: &Game, paths: &[String], out: &mut Out) -> Result<()> {
    if paths.len() > 1 {
        return Err(Error::Usage(format!("mod asset files: unexpected argument {}", paths[1])));
    }
    let prefix = paths.first().map(|p| p.replace('\\', "/")).unwrap_or_default();
    let mut all = game.romfs.files().map_err(|e| Error::Failed(format!("the game's files: {e}")))?;
    all.retain(|f| f.starts_with(&prefix));
    all.sort();
    // (in JSON mode the result has them)
    if out.mode() == OutputMode::Text {
        for f in &all {
            out.line(f.clone());
        }
    }
    if all.is_empty() {
        out.line(format!("no game file's path starts with {prefix}"));
    }
    out.result(json!({"files": all}));
    Ok(())
}

/// `json <path>`: the game's BYML file as JSON, by the mod API's reader (`content.read`'s), at `mod data`'s limit for a
/// whole document (a big table or map is over the scripts' own).
fn game_json(game: &Game, paths: &[String], out: &mut Out) -> Result<()> {
    let [given] = paths else {
        return Err(Error::Usage("mod asset json <path>: one BYML file's path in the RomFS".into()));
    };
    let rel = game.path_of(given)?;
    let text = content::read::doc_json_max(&game.plain(&rel)?, super::data::DOC_JSON)
        .map_err(|e| Error::Failed(format!("{rel}: {e}")))?;
    let value: Value = serde_json::from_str(&text).map_err(|e| Error::Failed(format!("{rel}: {e}")))?;
    if out.mode() == OutputMode::Text {
        out.line(serde_json::to_string_pretty(&value).unwrap_or(text));
    }
    out.result(json!({"path": rel, "document": value}));
    Ok(())
}

/// `--patch`'s files read as typed patches, in the order given (each with its name, for the errors).
fn typed_patches(a: &Args) -> Result<Vec<(String, Patch)>> {
    a.values("--patch")
        .map(|f| {
            let text = std::fs::read(f).map_err(|e| Error::io(Path::new(f), e))?;
            let p = Patch::parse(&text).map_err(|e| Error::Failed(format!("{f}: {e}")))?;
            let what = match p.kind {
                PatchKind::Texts => "a text archive",
                PatchKind::Flow => "an event flow",
                PatchKind::Links => "the sound links",
                PatchKind::Keys | PatchKind::Rows | PatchKind::Placements | PatchKind::Flags | PatchKind::Rails => {
                    return Ok((f.to_owned(), p));
                }
            };
            Err(Error::Failed(format!(
                "{f}: a \"{}\" patch changes {what}, not a BYML file: the preview takes the BYML kinds (ops, rows, \
                 placements, flags, rails)",
                p.kind.key()
            )))
        })
        .collect()
}

/// `data` (a BYML file, `rel` its path) with `patches`' ops applied in order. An error naming each op not applied, and
/// each `"where"` that matched nothing, when there is any, so nothing is written that only some of the ops made.
fn typed(data: &[u8], rel: &str, patches: &[(String, Patch)]) -> Result<Vec<u8>> {
    let mut doc = content::byml::Document::read(data).map_err(|e| {
        Error::Failed(format!("{rel}: not a BYML file, the only kind a patch is previewed on here ({e:?})"))
    })?;
    let uses: Vec<PatchUse<'_>> = patches.iter().map(|(_, p)| PatchUse { patch: p, layer: 0 }).collect();
    let done = content::patch::apply(&mut doc, &uses);
    // (a "where" that matched nothing is no failure to the game, which logs it; a preview of it is a mistyped selector)
    let mut each: Vec<(usize, usize, String)> = done
        .failures
        .iter()
        .map(|f| (f.patch, f.op, format!("{}: op {} not applied: {}", patches[f.patch].0, f.op + 1, f.why)))
        .chain(
            done.unmatched
                .iter()
                .map(|&(u, op)| (u, op, format!("{}: op {} matched nothing (its \"where\")", patches[u].0, op + 1))),
        )
        .collect();
    if !each.is_empty() {
        each.sort_by_key(|e| (e.0, e.1));
        let each: Vec<String> = each.into_iter().map(|e| e.2).collect();
        return Err(Error::Failed(format!(
            "{rel}: {} op(s) not applied, so nothing is written: {}",
            each.len(),
            each.join("; ")
        )));
    }
    doc.write().map_err(|e| Error::Failed(format!("{rel}: {e:?}")))
}

/// The player's game files, and a decoder of their `.zs`.
struct Game {
    romfs: Box<dyn Romfs>,
    decoder: std::cell::RefCell<Decoder>,
}

impl Game {
    fn open(cx: &BuilderCx<'_>) -> Result<Game> {
        let romfs = super::data::open_romfs(cx)?;
        let decoder = super::data::decoder(romfs.as_ref())?;
        Ok(Game { romfs, decoder: std::cell::RefCell::new(decoder) })
    }

    /// The game's path for a path as given: the RomFS path, `.zs` added when the game has it so.
    fn path_of(&self, given: &str) -> Result<String> {
        let mut p = given.replace('\\', "/");
        for prefix in [EXTRACTED, "romfs", "romfslite"] {
            if let Some(rest) = p.strip_prefix(prefix).and_then(|r| r.strip_prefix('/')) {
                p = rest.to_owned();
            }
        }
        if let Some(stem) = binpatch::target_of(&p) {
            p = stem.to_owned();
        }
        if p.is_empty() || p.split('/').any(|c| c.is_empty() || c == "." || c == "..") {
            return Err(Error::Usage(format!("mod asset: {given}: not a path in the RomFS")));
        }
        if self.romfs.has(&p) {
            return Ok(p);
        }
        let zs = format!("{p}.zs");
        if self.romfs.has(&zs) {
            return Ok(zs);
        }
        Err(Error::Failed(format!(
            "{given}: the game has no such file (nor {zs}) directly in the RomFS; a file inside a pack is not read"
        )))
    }

    /// The game's file, decompressed.
    fn plain(&self, rel: &str) -> Result<Vec<u8>> {
        let raw = self.romfs.read(rel).map_err(|e| Error::Failed(format!("{rel}: {e}")))?;
        self.unpack(&raw, rel)
    }

    fn unpack(&self, raw: &[u8], rel: &str) -> Result<Vec<u8>> {
        if !is_zs(rel) {
            return Ok(raw.to_vec());
        }
        self.decoder.borrow_mut().unpack(raw, rel).map_err(|e| Error::Failed(e.to_string()))
    }
}

fn is_zs(rel: &str) -> bool {
    rel.to_ascii_lowercase().ends_with(".zs")
}

/// The extracted copy's path in the RomFS's terms: the game path without its `.zs`.
fn plain_rel(rel: &str) -> &str {
    if is_zs(rel) { &rel[..rel.len() - 3] } else { rel }
}

/// The mod's folder.
struct Mod {
    dir: PathBuf,
}

impl Mod {
    /// The mod's patch of `rel` the game applies: `romfs/`'s, else `romfslite/`'s (a layer's `romfs/` over its
    /// `romfslite/`, as the loader takes them), its suffix in any case; else where a new one goes, `romfs/`.
    fn patch_path(&self, rel: &str) -> Result<PathBuf> {
        let name = format!("{rel}{}", binpatch::EXTENSION);
        Ok(self.patch_paths(rel)?.into_iter().next().unwrap_or_else(|| self.dir.join("romfs").join(&name)))
    }

    /// Every patch the mod has of `rel`, the one the game applies first, found as the loader finds them: each file of
    /// `romfs/`, then of `romfslite/`, whose path [`binpatch::target_of`] names a path of the same key as `rel` (any
    /// case, the loader's [`content::layers::key`]); in each root, the last by path first (the loader's walk goes by
    /// name order and keeps a path's last). A folder that cannot be read is an error, never taken as holding none.
    fn patch_paths(&self, rel: &str) -> Result<Vec<PathBuf>> {
        let want = content::layers::key(rel);
        let mut out = Vec::new();
        for top in ["romfs", "romfslite"] {
            let root = self.dir.join(top);
            let mut files = Vec::new();
            if !root.is_dir() {
                continue;
            }
            walk(&root, "", &mut files)?;
            let mut found: Vec<String> = files
                .into_iter()
                .filter(|f| binpatch::target_of(f).is_some_and(|t| content::layers::key(t) == want))
                .collect();
            found.sort_by(|a, b| b.as_bytes().cmp(a.as_bytes()));
            out.extend(found.into_iter().map(|f| root.join(f)));
        }
        Ok(out)
    }

    /// `paths` removed, all or none: each moved aside first (a name the loader takes for no patch), moved back when
    /// one cannot be, and the moved ones then deleted. A file moved aside that cannot be deleted is left under its
    /// aside name, which serves nothing. When one cannot be moved back, the error names it and its aside name.
    fn remove_all(&self, paths: &[PathBuf]) -> Result<()> {
        self.remove_all_with(paths, move_aside, move_back)
    }

    /// [`Mod::remove_all`], its moves made by `aside` and `back`.
    fn remove_all_with(
        &self,
        paths: &[PathBuf],
        aside: impl Fn(&Path, &str) -> std::io::Result<PathBuf>,
        back: impl Fn(&Path, &Path) -> std::io::Result<()>,
    ) -> Result<()> {
        let mut moved: Vec<(PathBuf, PathBuf)> = Vec::new();
        for p in paths {
            let name = p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
            match aside(p, &name) {
                Ok(to) => moved.push((p.clone(), to)),
                Err(e) => {
                    let stuck: Vec<String> = moved
                        .iter()
                        .rev()
                        .filter_map(|(from, at)| {
                            back(at, from).err().map(|why| {
                                format!("{} is left as {} ({why})", shown(&self.dir, from), shown(&self.dir, at))
                            })
                        })
                        .collect();
                    let what = if stuck.is_empty() {
                        "no patch of it was removed".to_owned()
                    } else {
                        format!(
                            "and some could not be put back, so they are not applied: {}; rename each back by hand",
                            stuck.join(", ")
                        )
                    };
                    return Err(Error::Failed(format!("{}: cannot be removed ({e}): {what}", shown(&self.dir, p))));
                }
            }
        }
        for (_, at) in &moved {
            let _ = std::fs::remove_file(at);
        }
        Ok(())
    }

    /// The mod's whole copy of `rel`, as the game serves it: `romfs/`'s over `romfslite/`'s. `romfs/<rel>` when it
    /// has none.
    fn whole_path(&self, rel: &str) -> PathBuf {
        let romfs = self.dir.join("romfs").join(rel);
        let lite = self.dir.join("romfslite").join(rel);
        if !romfs.is_file() && lite.is_file() { lite } else { romfs }
    }
    fn extracted_path(&self, rel: &str) -> PathBuf {
        self.dir.join(EXTRACTED).join(plain_rel(rel))
    }

    /// `extracted-assets/` kept out of git by a `.gitignore` of its own, `*`: git takes a deeper `.gitignore`'s
    /// rules over every one above it (the mod's, a repository's, the global excludes), so whatever those say, no file
    /// in the folder is ever added, and the mod's own `.gitignore` is never parsed or rewritten. Written before any
    /// game data, and again when it was changed.
    ///
    /// A deeper `.gitignore` inside the folder would take precedence over that `*` for its files: one is refused
    /// before any copy is written.
    ///
    /// No ignore rule keeps out a file git already tracks: where git is installed and the mod is in a work tree, a
    /// tracked file under the folder is refused too (`git ls-files`), before any copy. Without git, nothing tracks.
    fn ignore_extracted(&self) -> Result<()> {
        // (whether the mod is in a work tree by git's exit status alone, never its words, which are translated; no git,
        // or no work tree, is nothing to check. In one, git failing to list, a damaged index say, is refused)
        let git = |args: &[&str]| {
            std::process::Command::new("git")
                .args(args)
                .current_dir(&self.dir)
                .env("LC_ALL", "C")
                .env_remove("LANGUAGE")
                .output()
        };
        let o = match git(&["rev-parse", "--is-inside-work-tree"]) {
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
            Err(e) => return Err(Error::Failed(format!("git cannot run ({e}): {EXTRACTED}/ is not written"))),
            // (git failing where a repository is, one it rejects for its owner say, is refused: only a folder with no
            // `.git` in it or above it is taken as no work tree)
            Ok(o) if !o.status.success() && in_repository(&self.dir) => {
                return Err(Error::Failed(format!(
                    "git cannot read the repository this mod is in, so whether git tracks {EXTRACTED}/ is not known: {}",
                    String::from_utf8_lossy(&o.stderr).trim()
                )));
            }
            Ok(o) if !o.status.success() || o.stdout.trim_ascii() != b"true" => None,
            Ok(_) => match git(&["ls-files", "-z", "--", EXTRACTED]) {
                Ok(o) if o.status.success() => Some(o),
                Ok(o) => {
                    return Err(Error::Failed(format!(
                        "git ls-files failed, so whether git tracks {EXTRACTED}/ is not known: {}",
                        String::from_utf8_lossy(&o.stderr).trim()
                    )));
                }
                Err(e) => return Err(Error::Failed(format!("git cannot run ({e}): {EXTRACTED}/ is not written"))),
            },
        };
        if let Some(o) = o
            && let Some(first) = o.stdout.split(|&c| c == 0).find(|n| !n.is_empty())
        {
            return Err(Error::Failed(format!(
                "{}: git tracks it, so your game's files would be committed: run `git rm --cached -r {EXTRACTED}` (and \
                 commit that) first",
                String::from_utf8_lossy(first)
            )));
        }
        let dir = self.dir.join(EXTRACTED);
        let path = dir.join(".gitignore");
        no_link_in(&self.dir, &path)?;
        if dir.is_dir() {
            let mut all = Vec::new();
            walk(&dir, "", &mut all)?;
            if let Some(nested) = all.iter().find(|f| f.contains('/') && f.rsplit('/').next() == Some(".gitignore")) {
                return Err(Error::Failed(format!(
                    "{EXTRACTED}/{nested}: a .gitignore inside {EXTRACTED}/ could let git take your game's files: \
                     remove it"
                )));
            }
        }
        if std::fs::read(&path).is_ok_and(|b| b == IGNORE_ALL.as_bytes()) {
            return Ok(());
        }
        write(&path, IGNORE_ALL.as_bytes())
    }

    /// The file the mod makes of the game's at `rel` (decompressed), as the game serves it: its whole copy (which the
    /// game serves over its patch), else its patch applied, else `None` (the game's own). The patch's error when it
    /// is of another version of the game's file.
    fn modded(&self, game: &Game, rel: &str, original: &[u8]) -> Result<Option<Vec<u8>>> {
        self.modded_or_stale(game, rel, original)?.map_err(Error::Failed)
    }

    /// [`Mod::modded`], a patch made from another version of the game's file told apart (the inner `Err`, its
    /// message) from every other error (a file that cannot be read, a damaged patch or copy: the outer one).
    fn modded_or_stale(
        &self,
        game: &Game,
        rel: &str,
        original: &[u8],
    ) -> Result<std::result::Result<Option<Vec<u8>>, String>> {
        let whole = self.whole_path(rel);
        if whole.is_file() {
            let raw = std::fs::read(&whole).map_err(|e| Error::io(&whole, e))?;
            return game.unpack(&raw, rel).map(|d| Ok(Some(d)));
        }
        let patch = self.patch_path(rel)?;
        if patch.is_file() {
            let bytes = std::fs::read(&patch).map_err(|e| Error::io(&patch, e))?;
            let what = |e: binpatch::Error| format!("{}: {e}", shown(&self.dir, &patch));
            return match binpatch::apply(original, &bytes) {
                Ok(d) => Ok(Ok(Some(d))),
                Err(e @ binpatch::Error::OtherOriginal { .. }) => Ok(Err(what(e))),
                Err(e) => Err(Error::Failed(what(e))),
            };
        }
        Ok(Ok(None))
    }

    /// The file the mod makes of the game's ([`Mod::modded`]; `None`: the game's own), and whether the mod's patch is
    /// left out of it, as made from another version of the game's file (only with `force`: an error without).
    fn start(&self, game: &Game, rel: &str, original: &[u8], force: bool) -> Result<(Option<Vec<u8>>, bool)> {
        // (a patch of another version of the game's file, after an update: with --force the new file is extracted, the
        // old patch kept until `diff` writes the new one)
        // (only a patch of another version falls back; a damaged patch or copy, or one that cannot be read, is an error)
        match self.modded_or_stale(game, rel, original)? {
            Ok(m) => Ok((m, false)),
            Err(_) if force => Ok((None, true)),
            Err(why) => Err(Error::Failed(format!(
                "{why}; --force extracts this game's file to edit again, the old patch kept until `mod asset diff`"
            ))),
        }
    }

    /// `extract --patch`: the file with `patches` applied on what the mod makes of it, written to the previews' folder
    /// over any preview there: never the copy being edited, nor taken for one by `diff` and `status`.
    fn preview(&self, game: &Game, given: &str, force: bool, patches: &[(String, Patch)]) -> Result<Value> {
        let rel = game.path_of(given)?;
        let original = game.plain(&rel)?;
        let (modded, stale) = self.start(game, &rel, &original, force)?;
        let made = typed(modded.as_deref().unwrap_or(&original), &rel, patches)?;
        let target = self.dir.join(EXTRACTED).join(PREVIEW).join(plain_rel(&rel));
        no_link_in(&self.dir, &target)?;
        write(&target, &made)?;
        let note = if stale {
            "this game's file with the typed patches applied; the mod's asset patch was made from another version and is \
             left out"
        } else if modded.is_some() {
            "the game's file with the mod's changes, then the typed patches applied"
        } else {
            "the game's file with the typed patches applied"
        };
        Ok(json!({"path": shown(&self.dir, &target), "action": "previewed", "note": note, "game_path": rel}))
    }

    /// `extract` and `edit`: the copy to edit written (`action` the row's word).
    fn extract(&self, game: &Game, given: &str, force: bool, action: &str) -> Result<Value> {
        let rel = game.path_of(given)?;
        let original = game.plain(&rel)?;
        let target = self.extracted_path(&rel);
        let (modded, stale) = self.start(game, &rel, &original, force)?;
        if target.is_file() && !force {
            let now = std::fs::read(&target).map_err(|e| Error::io(&target, e))?;
            if now != *modded.as_deref().unwrap_or(&original) {
                return Err(Error::Failed(format!(
                    "{}: it has edits no patch holds yet: `mod asset diff` saves them, --force writes over them",
                    shown(&self.dir, &target)
                )));
            }
        }
        no_link_in(&self.dir, &target)?;
        write(&target, modded.as_deref().unwrap_or(&original))?;
        let from = if stale {
            "this game's file: the mod's patch was made from another version; make your edits again, then diff"
        } else if modded.is_some() {
            "the game's file with the mod's changes"
        } else {
            "the game's file"
        };
        Ok(json!({"path": shown(&self.dir, &target), "action": action, "note": from, "game_path": rel}))
    }

    /// Every copy under `extracted-assets/`, as paths there (dot files left out).
    fn extracted_files(&self) -> Result<Vec<String>> {
        let root = self.dir.join(EXTRACTED);
        if !root.is_dir() {
            return Ok(Vec::new());
        }
        let mut out = Vec::new();
        walk(&root, "", &mut out)?;
        // (its own .gitignore and a write's temporary file are not the game's: no name of the RomFS starts with `.`)
        out.retain(|p| !p.split('/').any(|c| c.starts_with('.')));
        out.sort();
        Ok(out.into_iter().map(|p| format!("{EXTRACTED}/{p}")).collect())
    }

    /// `diff`: one extracted file saved as its patch.
    fn diff(&self, game: &Game, given: &str) -> Result<Value> {
        let rel = game.path_of(given)?;
        let target = self.extracted_path(&rel);
        let edited = std::fs::read(&target).map_err(|e| Error::io(&target, e))?;
        let original = game.plain(&rel)?;
        let patch_path = self.patch_path(&rel)?;
        let shown_patch = shown(&self.dir, &patch_path);
        let whole = self.whole_path(&rel).is_file().then(|| {
            format!("romfs/{rel} ships the whole file too, and it is served: remove it, or `mod asset to-patch`")
        });
        if edited == original {
            // (every patch of it, not the one applied alone: another, romfslite/'s or another spelling's, would be
            // applied in its place)
            let all = self.patch_paths(&rel)?;
            if !all.is_empty() {
                self.remove_all(&all)?;
                let names: Vec<String> = all.iter().map(|p| shown(&self.dir, p)).collect();
                return Ok(json!({"path": shown_patch, "action": "removed", "removed": names,
                    "note": format!("the file is the game's again; removed {}", names.join(", "))}));
            }
            return Ok(json!({"path": shown(&self.dir, &target), "action": "unchanged", "note": "the game's file"}));
        }
        let patch = binpatch::make(&original, &edited).map_err(|e| Error::Failed(format!("{rel}: {e}")))?;
        if std::fs::read(&patch_path).is_ok_and(|p| binpatch::apply(&original, &p).is_ok_and(|r| r == edited)) {
            return Ok(json!({"path": shown_patch, "action": "unchanged", "note": whole}));
        }
        write(&patch_path, &patch)?;
        let note = whole.unwrap_or_else(|| format!("{} bytes", patch.len()));
        Ok(json!({"path": shown_patch, "action": "written", "note": note, "bytes": patch.len()}))
    }

    /// `to-patch`: a whole game file of the mod's made a patch.
    fn to_patch(&self, game: &Game, given: &str) -> Result<Value> {
        let rel = game.path_of(given)?;
        let whole = self.whole_path(&rel);
        if !whole.is_file() {
            return Err(Error::Failed(format!("{rel}: the mod ships no such file in romfs/ or romfslite/")));
        }
        let raw = std::fs::read(&whole).map_err(|e| Error::io(&whole, e))?;
        let edited = game.unpack(&raw, &rel)?;
        let original = game.plain(&rel)?;
        let patch_path = self.patch_path(&rel)?;
        if edited == original {
            std::fs::remove_file(&whole).map_err(|e| Error::io(&whole, e))?;
            return Ok(json!({"path": shown(&self.dir, &whole), "action": "removed",
                "note": "the game's own file, unchanged: nothing to patch"}));
        }
        let patch = binpatch::make(&original, &edited).map_err(|e| Error::Failed(format!("{rel}: {e}")))?;
        write(&patch_path, &patch)?;
        std::fs::remove_file(&whole).map_err(|e| Error::io(&whole, e))?;
        Ok(json!({"path": shown(&self.dir, &patch_path), "action": "written",
            "note": format!("{} bytes, in the place of the whole file's {}", patch.len(), raw.len()), "bytes": patch.len()}))
    }

    /// `status`: the mod's patches, whole game files and unsaved edits.
    fn status(&self, game: &Game) -> Result<Vec<Value>> {
        let mut rows = Vec::new();
        for top in ["romfs", "romfslite"] {
            let root = self.dir.join(top);
            let mut files = Vec::new();
            if root.is_dir() {
                walk(&root, "", &mut files)?;
            }
            files.sort();
            for f in &files {
                let shown_f = format!("{top}/{f}");
                if let Some(rel) = binpatch::target_of(f) {
                    let bytes = std::fs::read(root.join(f)).map_err(|e| Error::io(root.join(f), e))?;
                    let applied = self.patch_path(rel)?;
                    let state = match binpatch::head(&bytes) {
                        Err(e) => json!({"path": shown_f, "state": "damaged", "note": e.to_string()}),
                        Ok(_) if !game.romfs.has(rel) => {
                            json!({"path": shown_f, "state": "no game file", "note": format!("the game has no {rel}")})
                        }
                        Ok(_) if self.whole_path(rel).is_file() => {
                            json!({"path": shown_f, "state": "patch: not served",
                            "note": format!("the mod ships {rel} whole too, which the game serves")})
                        }
                        Ok(_) if applied != root.join(f) => json!({"path": shown_f,
                            "state": "patch: not served",
                            "note": format!("{} is applied instead", shown(&self.dir, &applied))}),
                        Ok(h) if h.fits(&game.plain(rel)?) => {
                            json!({"path": shown_f, "state": "patch: matches your game"})
                        }
                        Ok(_) => {
                            json!({"path": shown_f, "state": "patch: made from another version of the game's file",
                            "note": "`mod asset extract --force` writes this game's file to edit again, then `mod asset diff`"})
                        }
                    };
                    rows.push(state);
                } else if game.romfs.has(f) {
                    rows.push(json!({"path": shown_f, "state": "whole game file",
                        "note": format!("`mod asset to-patch {f}` makes it a patch")}));
                }
            }
        }
        for e in self.extracted_files()? {
            let Ok(rel) = game.path_of(&e) else {
                rows.push(json!({"path": e, "state": "no game file"}));
                continue;
            };
            let original = game.plain(&rel)?;
            let target = self.extracted_path(&rel);
            let now = std::fs::read(&target).map_err(|e| Error::io(&target, e))?;
            let saved = match self.modded(game, &rel, &original) {
                Ok(m) => now == *m.as_deref().unwrap_or(&original),
                Err(_) => false,
            };
            rows.push(json!({"path": e, "state": if saved { "saved" } else { "unsaved changes" },
                "note": (!saved).then_some("`mod asset diff` saves them")}));
        }
        Ok(rows)
    }
}

/// A path shown from the mod's folder, with `/`.
fn shown(dir: &Path, p: &Path) -> String {
    p.strip_prefix(dir).unwrap_or(p).to_string_lossy().replace('\\', "/")
}

/// `data` written at `path`, its folders made: whole or not at all, a file there before kept until the new one is
/// complete (written beside it, then moved over it, so another name of that file, a hard link, keeps the old one).
pub(crate) fn write(path: &Path, data: &[u8]) -> Result<()> {
    if let Some(d) = path.parent() {
        std::fs::create_dir_all(d).map_err(|e| Error::io(d, e))?;
    }
    // (a name of its own beside it, made new: never a file already there)
    let name = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let nanos = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_nanos());
    let tmp = path.with_file_name(format!(".{name}.{}-{nanos}.tmp", std::process::id()));
    // (a name already there is not this write's: the error, and nothing removed)
    let mut file =
        std::fs::OpenOptions::new().write(true).create_new(true).open(&tmp).map_err(|e| Error::io(&tmp, e))?;
    let done = std::io::Write::write_all(&mut file, data).and_then(|()| file.sync_all()).and_then(|()| {
        drop(file);
        std::fs::rename(&tmp, path)
    });
    if let Err(e) = done {
        let _ = std::fs::remove_file(&tmp);
        return Err(Error::io(path, e));
    }
    Ok(())
}

/// `p` moved to a new name beside it (`.<name>.<pid>.<n>.removed`, the first `n` free) that the loader takes for no
/// patch, never over a file, however it came to be there: linked there, which fails where the name is taken, then its
/// own name removed; where the file system makes no hard links (FAT, exFAT), renamed by a move that refuses a name
/// taken ([`rename_noreplace`]). Where neither can be made, the error, `p` left as it was.
fn move_aside(p: &Path, name: &str) -> std::io::Result<PathBuf> {
    move_aside_with(p, name, |a, b| std::fs::hard_link(a, b), rename_noreplace)
}

/// [`move_aside`], its link made by `link` and its move by `rename`.
fn move_aside_with(
    p: &Path,
    name: &str,
    link: impl Fn(&Path, &Path) -> std::io::Result<()>,
    rename: impl Fn(&Path, &Path) -> std::io::Result<()>,
) -> std::io::Result<PathBuf> {
    for n in 0u32..10_000 {
        let to = p.with_file_name(format!(".{name}.{}.{n}.removed", std::process::id()));
        match link(p, &to) {
            Ok(()) => {
                if let Err(e) = std::fs::remove_file(p) {
                    let _ = std::fs::remove_file(&to);
                    return Err(e);
                }
                return Ok(to);
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {}
            Err(_) => match rename(p, &to) {
                Ok(()) => return Ok(to),
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {}
                Err(e) => return Err(e),
            },
        }
    }
    Err(std::io::Error::other("no free name to move it aside to"))
}

/// A file moved aside put back under its name, never over a file that has the name now: linked back, else moved by
/// [`rename_noreplace`]. The error where it could not be.
fn move_back(at: &Path, from: &Path) -> std::io::Result<()> {
    match std::fs::hard_link(at, from) {
        Ok(()) => {
            let _ = std::fs::remove_file(at);
            Ok(())
        }
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => Err(e),
        Err(_) => rename_noreplace(at, from),
    }
}

/// `from` renamed `to` only where nothing has the name `to`, in one step (AlreadyExists where it does): Linux's
/// `renameat2(RENAME_NOREPLACE)`, macOS's `renamex_np(RENAME_EXCL)`, Windows's `MoveFileExW` without
/// `MOVEFILE_REPLACE_EXISTING`. Elsewhere, or where the file system refuses the flag (some FUSE drivers), an error
/// and `from` left as it was.
#[allow(unsafe_code)]
fn rename_noreplace(from: &Path, to: &Path) -> std::io::Result<()> {
    #[cfg(any(target_os = "linux", target_os = "android", target_os = "macos", target_os = "ios"))]
    {
        use std::os::unix::ffi::OsStrExt as _;
        let c = |p: &Path| {
            std::ffi::CString::new(p.as_os_str().as_bytes())
                .map_err(|_| std::io::Error::new(std::io::ErrorKind::InvalidInput, "a NUL in the path"))
        };
        let (f, t) = (c(from)?, c(to)?);
        // SAFETY: two NUL-terminated paths that live through the call.
        #[cfg(any(target_os = "linux", target_os = "android"))]
        let r =
            unsafe { libc::renameat2(libc::AT_FDCWD, f.as_ptr(), libc::AT_FDCWD, t.as_ptr(), libc::RENAME_NOREPLACE) };
        // SAFETY: as above.
        #[cfg(any(target_os = "macos", target_os = "ios"))]
        let r = unsafe { libc::renamex_np(f.as_ptr(), t.as_ptr(), libc::RENAME_EXCL) };
        if r == 0 { Ok(()) } else { Err(std::io::Error::last_os_error()) }
    }
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt as _;
        #[link(name = "kernel32")]
        unsafe extern "system" {
            fn MoveFileExW(existing: *const u16, new: *const u16, flags: u32) -> i32;
        }
        let w = |p: &Path| p.as_os_str().encode_wide().chain(Some(0)).collect::<Vec<u16>>();
        let (f, t) = (w(from), w(to));
        // SAFETY: two NUL-terminated wide paths that live through the call; flags 0: never replace, same volume only.
        if unsafe { MoveFileExW(f.as_ptr(), t.as_ptr(), 0) } != 0 {
            Ok(())
        } else {
            Err(std::io::Error::last_os_error())
        }
    }
    #[cfg(not(any(windows, target_os = "linux", target_os = "android", target_os = "macos", target_os = "ios")))]
    {
        let _ = (from, to);
        Err(std::io::Error::new(std::io::ErrorKind::Unsupported, "no rename that refuses a name taken here"))
    }
}

/// `path`, under the mod's `extracted-assets/`, reached through no link: each folder from `extracted-assets/` itself
/// down to `path`, and `path`, that exists is no symbolic link (nor junction), so a write there stays in the folder
/// and never lands in a file git tracks elsewhere.
fn no_link_in(dir: &Path, path: &Path) -> Result<()> {
    let root = dir.join(EXTRACTED);
    let rest = path.strip_prefix(&root).unwrap_or(Path::new(""));
    let mut at = root.clone();
    let check = |p: &Path| match std::fs::symlink_metadata(p) {
        Ok(m) if m.file_type().is_symlink() || is_junction(&m) => Err(Error::Failed(format!(
            "{}: a link: {EXTRACTED}/ and the folders in it must be real folders, so your game's files stay in it",
            shown(dir, p)
        ))),
        _ => Ok(()),
    };
    check(&at)?;
    for c in rest.components() {
        at.push(c);
        check(&at)?;
    }
    Ok(())
}

#[cfg(windows)]
fn is_junction(m: &std::fs::Metadata) -> bool {
    use std::os::windows::fs::MetadataExt as _;
    m.file_attributes() & 0x400 != 0 // (FILE_ATTRIBUTE_REPARSE_POINT)
}
#[cfg(not(windows))]
fn is_junction(_: &std::fs::Metadata) -> bool {
    false
}

/// Whether `dir` is in a git repository by what is on disk, not git's word: `GIT_DIR` set, or a `.git` (a folder, or
/// a worktree's file) in it or any folder above it.
fn in_repository(dir: &Path) -> bool {
    if std::env::var_os("GIT_DIR").is_some() {
        return true;
    }
    let dir = std::fs::canonicalize(dir).unwrap_or_else(|_| dir.to_path_buf());
    dir.ancestors().any(|d| std::fs::symlink_metadata(d.join(".git")).is_ok())
}

/// The files under `dir` (`rel` its path), links left out.
fn walk(dir: &Path, rel: &str, out: &mut Vec<String>) -> Result<()> {
    for e in std::fs::read_dir(dir).map_err(|e| Error::io(dir, e))? {
        let e = e.map_err(|e| Error::io(dir, e))?;
        let name = e.file_name().to_string_lossy().into_owned();
        let sub = if rel.is_empty() { name } else { format!("{rel}/{name}") };
        let kind = e.file_type().map_err(|err| Error::io(e.path(), err))?;
        if kind.is_dir() {
            walk(&e.path(), &sub, out)?;
        } else if kind.is_file() {
            out.push(sub);
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use crate::testing::{FakeBuilder, Scratch};

    /// Made-up "game" bytes: a table of rows.
    fn table() -> Vec<u8> {
        (0..20_000u32).flat_map(|i| [b'R', b'o', b'w', (i % 251) as u8]).collect()
    }

    /// A made-up game (one `.zs` file and one plain one) and a mod folder.
    fn setup(name: &str) -> (Scratch, FakeBuilder, std::path::PathBuf) {
        let v = Scratch::new(name);
        v.write("game/romfs/Data/Table.bin.zs", build_assets::zs::compress(&table()));
        v.write("game/romfs/UI/Plain.txt", "plain game text");
        v.write("mod/mod.toml", "id = \"a/b\"\nversion = \"1.0.0\"\n");
        let mut b = FakeBuilder::new(name);
        b.version_dir = Some(v.path().join("game"));
        let m = v.path().join("mod");
        (v, b, m)
    }

    #[test]
    fn extract_edit_diff_and_status() {
        let (_v, b, m) = setup("asset");
        let md = m.to_string_lossy().into_owned();
        let run = |args: &[&str]| {
            let mut all = vec!["asset"];
            all.extend_from_slice(args);
            all.extend_from_slice(&["--mod", &md]);
            let (r, text) = b.run(&all);
            assert!(r.is_ok(), "{args:?}: {text}");
            text
        };
        run(&["extract", "Data/Table.bin", "UI/Plain.txt"]);
        let copy = m.join("extracted-assets/Data/Table.bin");
        assert_eq!(std::fs::read(&copy).unwrap(), table(), "decompressed, its .zs left off");
        assert_eq!(std::fs::read_to_string(m.join("extracted-assets/.gitignore")).unwrap(), super::IGNORE_ALL);
        assert!(!crate::files::shipped(&m).unwrap().iter().any(|f| f.rel.starts_with("extracted-assets")));

        // (nothing edited: no patch)
        assert!(run(&["diff"]).contains("unchanged"));
        assert!(!m.join("romfs").exists());

        let mut edited = table();
        edited[4000..4004].copy_from_slice(b"MOD!");
        std::fs::write(&copy, &edited).unwrap();
        assert!(run(&["status"]).contains("unsaved changes"));
        assert!(run(&["diff"]).contains("written"));
        let patch = m.join("romfs/Data/Table.bin.zs.lspatch");
        assert!(std::fs::metadata(&patch).unwrap().len() < 300, "a small edit, a small patch");
        let status = run(&["status"]);
        assert!(status.contains("patch: matches your game") && status.contains("saved"), "{status}");
        assert!(run(&["diff"]).contains("unchanged"));

        // (edit: the copy made again from the game and the patch; an unsaved edit is not written over)
        std::fs::write(&copy, b"scribbled").unwrap();
        let (r, _) = b.run(&["asset", "edit", "Data/Table.bin", "--mod", &md]);
        assert!(r.is_err(), "unsaved edits are kept");
        run(&["edit", "Data/Table.bin", "--force"]);
        assert_eq!(std::fs::read(&copy).unwrap(), edited);

        // (the game's own again: the patch removed)
        std::fs::write(&copy, table()).unwrap();
        assert!(run(&["diff", "Data/Table.bin.zs"]).contains("removed"));
        assert!(!patch.exists());
    }

    /// A made-up BYML file of the game's: `{"Name": "Old", "Speed": 3}`.
    fn list() -> Vec<u8> {
        use content::byml::{Dict, Document, Node};
        let mut d = Dict::new();
        d.insert("Name", Node::String(b"Old".to_vec()));
        d.insert("Speed", Node::Int(3));
        Document { big_endian: false, version: 7, root: Some(Node::Dict(d)) }.write().unwrap()
    }

    /// `files` lists the game's paths under a prefix and `json` shows a BYML file, with no mod folder: they read
    /// the game's files only. In JSON mode what they show is in the result alone, not in the notes again.
    #[test]
    fn the_game_s_paths_and_a_byml_file_as_json_need_no_mod() {
        let (v, mut b, _m) = setup("asset-files");
        v.write("game/romfs/Data/List.byml.zs", build_assets::zs::compress(&list()));
        let (r, text) = b.run(&["asset", "files", "Data/"]);
        assert!(r.is_ok(), "{text}");
        assert!(text.contains("Data/List.byml.zs") && text.contains("Data/Table.bin.zs"), "{text}");
        assert!(!text.contains("UI/Plain.txt"), "only those under the prefix: {text}");
        let (r, text) = b.run(&["asset", "json", "Data/List.byml"]);
        assert!(r.is_ok(), "{text}");
        assert!(text.contains("\"Name\"") && text.contains("Old") && text.contains("\"Speed\""), "{text}");
        let (r, text) = b.run(&["asset", "json", "Data/Table.bin"]);
        assert!(r.is_err(), "not a BYML file: {text}");
        b.output = crate::cx::OutputMode::Json;
        let (_, text) = b.run(&["asset", "files", "Data/"]);
        assert_eq!(text.matches("Data/List.byml.zs").count(), 1, "{text}");
        let (_, text) = b.run(&["asset", "json", "Data/List.byml"]);
        assert_eq!(text.matches("Old").count(), 1, "{text}");
    }

    /// A document's JSON past the scripts' limit (256 KiB) is shown whole, at `mod data`'s.
    #[test]
    fn json_shows_a_document_past_the_scripts_limit() {
        use content::byml::{Document, Node};
        let (v, b, _m) = setup("asset-json-big");
        let big = Node::Array(vec![Node::Int(1_000_000); 60_000]);
        let doc = Document { big_endian: false, version: 7, root: Some(big) }.write().unwrap();
        v.write("game/romfs/Data/Big.byml", doc);
        let (r, text) = b.run(&["asset", "json", "Data/Big.byml"]);
        assert!(r.is_ok(), "{:?}", r.err().map(|e| e.to_string()));
        assert_eq!(text.matches("1000000").count(), 60_000, "every value");
    }

    /// A mod beside a game with [`list`] as `Data/List.byml.zs`, for the previews: `run` gives a command's outcome, its
    /// error's words (empty when done) and what it printed; `patch` writes a typed patch's file.
    struct Previews {
        v: Scratch,
        b: FakeBuilder,
        m: std::path::PathBuf,
    }

    impl Previews {
        fn new(name: &str) -> Previews {
            let (v, b, m) = setup(name);
            v.write("game/romfs/Data/List.byml.zs", build_assets::zs::compress(&list()));
            Previews { v, b, m }
        }
        fn run(&self, args: &[&str]) -> (bool, String, String) {
            let md = self.m.to_string_lossy().into_owned();
            let mut all = vec!["asset"];
            all.extend_from_slice(args);
            all.extend_from_slice(&["--mod", &md]);
            let (r, text) = self.b.run(&all);
            (r.is_ok(), r.err().map(|e| e.to_string()).unwrap_or_default(), text)
        }
        fn ok(&self, args: &[&str]) -> String {
            let (ok, why, text) = self.run(args);
            assert!(ok, "{args:?}: {why}\n{text}");
            text
        }
        fn refused(&self, args: &[&str]) -> String {
            let (ok, why, text) = self.run(args);
            assert!(!ok, "{args:?} is refused: {text}");
            why
        }
        fn patch(&self, name: &str, ops: &str) -> String {
            let p = self.v.path().join(name);
            std::fs::write(&p, format!(r#"{{"target": "Data/List.byml.zs", {ops}}}"#)).unwrap();
            p.to_string_lossy().into_owned()
        }
        fn preview(&self) -> std::path::PathBuf {
            self.m.join("extracted-assets/.preview/Data/List.byml")
        }
        fn json(path: &std::path::Path) -> serde_json::Value {
            serde_json::from_str(&content::read::doc_json(&std::fs::read(path).unwrap()).unwrap()).unwrap()
        }
    }

    /// `extract --patch` writes the file with the typed patches' ops applied. An op that is not applied, or a
    /// `"where"` that matches nothing (no failure to the game, which logs it, but a mistyped selector here), is an
    /// error naming it, and nothing is written.
    #[test]
    fn a_preview_is_written_only_when_every_op_applies() {
        let p = Previews::new("asset-typed");
        let good = p.patch("good.json", r#""ops": [{"op": "set", "path": "Name", "value": "New"}]"#);
        let bad = p.patch(
            "bad.json",
            r#""ops": [{"op": "set", "path": "Speed", "value": 5}, {"op": "remove", "path": "Missing"}]"#,
        );
        let nowhere = p.patch(
            "nowhere.json",
            r#""placements": [{"op": "set", "where": {"actor": "Obj_Nope*"}, "path": "Gyaml", "value": "X"}]"#,
        );
        let why = p.refused(&["extract", "Data/List.byml", "--patch", &good, "--patch", &bad]);
        assert!(why.contains("bad.json: op 2 not applied"), "{why}");
        let why = p.refused(&["extract", "Data/List.byml", "--patch", &nowhere]);
        assert!(why.contains("nowhere.json: op 1 matched nothing"), "{why}");
        assert!(!p.preview().exists(), "nothing that only some of the ops made");

        p.ok(&["extract", "Data/List.byml", "--patch", &good]);
        assert_eq!(Previews::json(&p.preview()), serde_json::json!({"Name": "New", "Speed": 3}));
    }

    /// What a preview does not take is refused: `--patch` on another subcommand (before a patch file is read), more
    /// than one path (a later one's failure would leave the earlier ones written), a patch that is not applied to BYML,
    /// and a file that is not BYML.
    #[test]
    fn a_preview_is_of_one_byml_file_and_extract_s_alone() {
        let p = Previews::new("asset-typed-refused");
        for sub in [&["files"][..], &["json", "Data/List.byml"], &["diff"], &["edit", "Data/List.byml"]] {
            let mut all = sub.to_vec();
            all.extend_from_slice(&["--patch", "no-such.json"]);
            let why = p.refused(&all);
            assert!(why.contains("--patch is extract's"), "{sub:?}: {why}");
        }
        let good = p.patch("good.json", r#""ops": [{"op": "set", "path": "Name", "value": "New"}]"#);
        let why = p.refused(&["extract", "Data/List.byml", "UI/Plain.txt", "--patch", &good]);
        assert!(why.contains("one path"), "{why}");
        let flow = p.patch("flow.json", r#""flow": [{"op": "params", "event": "Event1", "set": {"Count": 2}}]"#);
        let why = p.refused(&["extract", "Data/List.byml", "--patch", &flow]);
        assert!(why.contains("flow.json") && why.contains("an event flow, not a BYML file"), "{why}");
        let why = p.refused(&["extract", "UI/Plain.txt", "--patch", &good]);
        assert!(why.contains("UI/Plain.txt: not a BYML file"), "{why}");
        assert!(!p.m.join("extracted-assets/.preview").exists(), "nothing written");
    }

    /// #4505 review 8672: a preview is apart from the copy being edited. Previewed again it is written over, made from
    /// the same file each time (a relative op is not applied on the last preview); the modder's copy and its unsaved
    /// edits are left as they are; and `diff` and `status` never take it for one, so its changes, which the game makes
    /// itself from the typed patch, are in no asset patch.
    #[test]
    fn a_preview_is_made_again_and_never_saved_as_an_asset_patch() {
        let p = Previews::new("asset-preview");
        let add = p.patch("add.json", r#""ops": [{"op": "set", "path": "Speed", "value": {"$add": 1}}]"#);
        for _ in 0..2 {
            p.ok(&["extract", "Data/List.byml", "--patch", &add]);
            assert_eq!(Previews::json(&p.preview())["Speed"], 4, "added once");
        }
        let text = p.ok(&["diff"]) + &p.ok(&["status"]);
        assert!(text.contains("nothing to do") && !text.contains("List"), "{text}");
        assert!(!p.m.join("romfs").exists(), "no asset patch");

        // (beside a copy with unsaved edits)
        p.ok(&["extract", "Data/List.byml"]);
        let copy = p.m.join("extracted-assets/Data/List.byml");
        let mut doc = content::byml::Document::read(&std::fs::read(&copy).unwrap()).unwrap();
        doc.root.as_mut().unwrap().as_dict_mut().unwrap().set("Name", content::byml::Node::String(b"Mine".to_vec()));
        let edited = doc.write().unwrap();
        assert_ne!(edited, list(), "an edit to keep");
        std::fs::write(&copy, &edited).unwrap();
        p.ok(&["extract", "Data/List.byml", "--patch", &add]);
        assert_eq!(std::fs::read(&copy).unwrap(), edited, "the copy as it was");
        p.ok(&["diff"]);
        // (the edits saved: the next preview starts from them, and the patch holds them alone)
        p.ok(&["extract", "Data/List.byml", "--patch", &add]);
        assert_eq!(Previews::json(&p.preview()), serde_json::json!({"Name": "Mine", "Speed": 4}));
        p.ok(&["edit", "Data/List.byml", "--force"]);
        assert_eq!(std::fs::read(&copy).unwrap(), edited, "the asset patch holds the edits, not the preview's");
    }

    /// With `--force`, a preview over an asset patch made from another version of the game's file says it left that
    /// patch out; without, it is refused.
    #[test]
    fn a_preview_says_when_the_mod_s_asset_patch_is_left_out() {
        let p = Previews::new("asset-preview-stale");
        p.ok(&["extract", "Data/List.byml"]);
        let doc = |name: &str, speed: i32| {
            use content::byml::{Dict, Document, Node};
            let mut d = Dict::new();
            d.insert("Name", Node::String(name.as_bytes().to_vec()));
            d.insert("Speed", Node::Int(speed));
            Document { big_endian: false, version: 7, root: Some(Node::Dict(d)) }.write().unwrap()
        };
        std::fs::write(p.m.join("extracted-assets/Data/List.byml"), doc("Mine", 3)).unwrap();
        p.ok(&["diff"]);
        p.v.write("game/romfs/Data/List.byml.zs", build_assets::zs::compress(&doc("Updated", 7)));
        let add = p.patch("add.json", r#""ops": [{"op": "set", "path": "Speed", "value": {"$add": 1}}]"#);
        assert!(p.refused(&["extract", "Data/List.byml", "--patch", &add]).contains("another version"));
        let text = p.ok(&["extract", "Data/List.byml", "--patch", &add, "--force"]);
        assert!(text.contains("another version") && text.contains("left out"), "{text}");
        assert_eq!(Previews::json(&p.preview()), serde_json::json!({"Name": "Updated", "Speed": 8}));
    }

    #[test]
    fn a_whole_file_becomes_a_patch_and_a_game_update_is_seen() {
        let (v, b, m) = setup("asset-to-patch");
        let md = m.to_string_lossy().into_owned();
        let mut edited = table();
        edited[10] = 0;
        v.write("mod/romfs/Data/Table.bin.zs", build_assets::zs::compress(&edited));
        let (r, text) = b.run(&["asset", "status", "--mod", &md]);
        assert!(r.is_ok() && text.contains("whole game file"), "{text}");
        let (r, text) = b.run(&["asset", "to-patch", "romfs/Data/Table.bin.zs", "--mod", &md]);
        assert!(r.is_ok(), "{text}");
        assert!(!m.join("romfs/Data/Table.bin.zs").exists());
        // (extract starts from the mod's changes)
        let (r, _) = b.run(&["asset", "extract", "Data/Table.bin", "--mod", &md]);
        assert!(r.is_ok());
        assert_eq!(std::fs::read(m.join("extracted-assets/Data/Table.bin")).unwrap(), edited);
        // (the game updated: the patch's original is not this game's file)
        let mut updated = table();
        updated[50_000] ^= 1;
        v.write("game/romfs/Data/Table.bin.zs", build_assets::zs::compress(&updated));
        let (r, text) = b.run(&["asset", "status", "--mod", &md]);
        assert!(r.is_ok() && text.contains("another version"), "{text}");
        // (extract --force: this game's file to edit again, the old patch kept)
        let (r, text) = b.run(&["asset", "extract", "Data/Table.bin", "--force", "--mod", &md]);
        assert!(r.is_ok() && text.contains("another version"), "{text}");
        assert_eq!(std::fs::read(m.join("extracted-assets/Data/Table.bin")).unwrap(), updated);
        assert!(m.join("romfs/Data/Table.bin.zs.lspatch").is_file());
        let (r, text) = b.run(&["asset", "edit", "Data/Table.bin", "--mod", &md]);
        assert!(r.is_err_and(|e| e.to_string().contains("another version")), "{text}");
        // (a damaged patch is an error, --force or not: never the game's file in its place)
        let p = m.join("romfs/Data/Table.bin.zs.lspatch");
        let mut bad = std::fs::read(&p).unwrap();
        bad[8] = 9;
        std::fs::write(&p, &bad).unwrap();
        let (r, _) = b.run(&["asset", "extract", "Data/Table.bin", "--force", "--mod", &md]);
        assert!(r.is_err_and(|e| !e.to_string().contains("another version")));
        // (paths that are not the game's)
        assert!(b.run(&["asset", "extract", "../x", "--mod", &md]).0.is_err());
        assert!(b.run(&["asset", "extract", "No/Such.bin", "--mod", &md]).0.is_err());
    }

    #[test]
    fn whole_files_win_suffixes_in_any_case_and_the_ignore_file_is_kept() {
        let (v, b, m) = setup("asset-rules");
        let md = m.to_string_lossy().into_owned();
        let mut edited = table();
        edited[0] = b'X';
        let patch = content::binpatch::make(&table(), &edited).unwrap();
        v.write("mod/romfs/Data/Table.bin.zs.LSPATCH", &patch);
        // (the upper-case patch is the mod's: status lists it, diff writes over it, never a second one)
        let (r, text) = b.run(&["asset", "status", "--mod", &md]);
        assert!(r.is_ok() && text.contains("Table.bin.zs.LSPATCH: patch: matches your game"), "{text}");
        let gi = b"keep\xff\n!extracted-assets/\n".to_vec();
        std::fs::write(m.join(".gitignore"), &gi).unwrap();
        assert!(b.run(&["asset", "extract", "Data/Table.bin", "--mod", &md]).0.is_ok());
        assert_eq!(std::fs::read(m.join("extracted-assets/Data/Table.bin")).unwrap(), edited);
        assert_eq!(std::fs::read(m.join(".gitignore")).unwrap(), gi, "the mod's own never rewritten");
        let mut again = edited.clone();
        again[1] = b'Y';
        std::fs::write(m.join("extracted-assets/Data/Table.bin"), &again).unwrap();
        assert!(b.run(&["asset", "diff", "--mod", &md]).0.is_ok());
        let names: Vec<String> = std::fs::read_dir(m.join("romfs/Data"))
            .unwrap()
            .map(|e| e.unwrap().file_name().to_string_lossy().into_owned())
            .collect();
        assert_eq!(names, ["Table.bin.zs.LSPATCH"]);
        // (a whole copy in romfslite/ is what the game serves over the patch: extract gives it, to-patch takes it)
        let whole = table().iter().map(|c| c ^ 1).collect::<Vec<_>>();
        v.write("mod/romfslite/Data/Table.bin.zs", build_assets::zs::compress(&whole));
        let (r, _) = b.run(&["asset", "extract", "Data/Table.bin", "--force", "--mod", &md]);
        assert!(r.is_ok());
        assert_eq!(std::fs::read(m.join("extracted-assets/Data/Table.bin")).unwrap(), whole);
        assert!(b.run(&["asset", "to-patch", "Data/Table.bin", "--mod", &md]).0.is_ok());
        assert!(!m.join("romfslite/Data/Table.bin.zs").exists());
        // (git itself, where it is installed: the folder's own `*` wins over the mod's negation)
        let git = |args: &[&str]| std::process::Command::new("git").args(args).current_dir(&m).output();
        if git(&["init", "-q"]).is_ok_and(|o| o.status.success()) {
            let ignored = git(&["check-ignore", "-q", "extracted-assets/Data/Table.bin"]).unwrap();
            assert!(ignored.status.success(), "git ignores the copies");
        }
    }

    #[test]
    fn a_manifestless_romfslite_mod_and_its_patch_and_a_nested_ignore_file() {
        let (v, b, m) = setup("asset-lite");
        std::fs::remove_file(m.join("mod.toml")).unwrap();
        let mut edited = table();
        edited[3] = b'L';
        v.write("mod/romfslite/Data/Table.bin.zs.lspatch", content::binpatch::make(&table(), &edited).unwrap());
        let md = m.to_string_lossy().into_owned();
        let (r, text) = b.run(&["asset", "status", "--mod", &md]);
        assert!(r.is_ok() && text.contains("romfslite/Data/Table.bin.zs.lspatch: patch: matches your game"), "{text}");
        // (romfslite/'s patch is the one the game applies: extract starts from it, diff writes it)
        assert!(b.run(&["asset", "extract", "Data/Table.bin", "--mod", &md]).0.is_ok());
        assert_eq!(std::fs::read(m.join("extracted-assets/Data/Table.bin")).unwrap(), edited);
        edited[4] = b'M';
        std::fs::write(m.join("extracted-assets/Data/Table.bin"), &edited).unwrap();
        assert!(b.run(&["asset", "diff", "--mod", &md]).0.is_ok());
        assert!(!m.join("romfs").exists(), "no second patch in romfs/");
        let p = std::fs::read(m.join("romfslite/Data/Table.bin.zs.lspatch")).unwrap();
        assert_eq!(content::binpatch::apply(&table(), &p).unwrap(), edited);
        // (a .gitignore inside extracted-assets/ is refused before any copy is written)
        v.write("mod/extracted-assets/UI/.gitignore", "!*\n");
        let (r, _) = b.run(&["asset", "extract", "UI/Plain.txt", "--mod", &md]);
        assert!(r.is_err());
        assert!(!m.join("extracted-assets/UI/Plain.txt").exists());
    }

    #[test]
    fn of_two_spellings_of_the_suffix_the_last_by_name_is_the_patch() {
        let (v, b, m) = setup("asset-case");
        let md = m.to_string_lossy().into_owned();
        let one = |c: u8| {
            let mut e = table();
            e[0] = c;
            content::binpatch::make(&table(), &e).unwrap()
        };
        // ("LSPATCH" sorts before "lspatch": the lower-case one is the loader's, and so this tool's)
        v.write("mod/romfs/Data/Table.bin.zs.LSPATCH", one(b'A'));
        v.write("mod/romfs/Data/Table.bin.zs.lspatch", one(b'B'));
        if std::fs::read_dir(m.join("romfs/Data")).unwrap().count() < 2 {
            return; // (a file system that folds case holds one of them)
        }
        assert!(b.run(&["asset", "extract", "Data/Table.bin", "--mod", &md]).0.is_ok());
        assert_eq!(std::fs::read(m.join("extracted-assets/Data/Table.bin")).unwrap()[0], b'B');
        let (r, text) = b.run(&["asset", "status", "--mod", &md]);
        assert!(r.is_ok(), "{text}");
        assert!(
            text.contains("Table.bin.zs.LSPATCH: patch: not served (romfs/Data/Table.bin.zs.lspatch is applied"),
            "{text}"
        );
    }

    #[test]
    fn a_file_git_tracks_in_extracted_assets_is_refused() {
        let (v, b, m) = setup("asset-tracked");
        let md = m.to_string_lossy().into_owned();
        let git = |args: &[&str]| std::process::Command::new("git").args(args).current_dir(&m).output();
        if !git(&["init", "-q"]).is_ok_and(|o| o.status.success()) {
            return; // (no git here: nothing tracks)
        }
        v.write("mod/extracted-assets/UI/Plain.txt", "committed by mistake");
        assert!(git(&["add", "-f", "extracted-assets/UI/Plain.txt"]).unwrap().status.success());
        for sub in ["extract", "edit"] {
            let (r, _) = b.run(&["asset", sub, "UI/Plain.txt", "--force", "--mod", &md]);
            assert!(r.is_err_and(|e| e.to_string().contains("git rm --cached -r extracted-assets")), "{sub}");
        }
        assert_eq!(std::fs::read(m.join("extracted-assets/UI/Plain.txt")).unwrap(), b"committed by mistake");
        assert!(git(&["rm", "-q", "--cached", "-r", "extracted-assets"]).unwrap().status.success());
        assert!(b.run(&["asset", "extract", "UI/Plain.txt", "--force", "--mod", &md]).0.is_ok());
    }

    #[test]
    fn reverting_removes_every_patch_of_the_file_and_a_broken_git_is_refused() {
        let (v, b, m) = setup("asset-revert");
        let md = m.to_string_lossy().into_owned();
        let mut e = table();
        e[0] = b'Q';
        let p = content::binpatch::make(&table(), &e).unwrap();
        v.write("mod/romfs/Data/Table.bin.zs.lspatch", &p);
        v.write("mod/romfslite/data/TABLE.bin.zs.LsPatch", &p);
        v.write("mod/extracted-assets/Data/Table.bin", table());
        // (all or none: a patch that cannot be removed leaves every one in place)
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt as _;
            let lite = m.join("romfslite/data");
            std::fs::set_permissions(&lite, std::fs::Permissions::from_mode(0o555)).unwrap();
            // (root writes a read-only folder anyway (CI's containers): there nothing would be refused, so no run)
            let held = std::fs::write(lite.join(".probe"), b"").is_err();
            let r = if held { b.run(&["asset", "diff", "--mod", &md]).0 } else { Ok(()) };
            std::fs::set_permissions(&lite, std::fs::Permissions::from_mode(0o755)).unwrap();
            let _ = std::fs::remove_file(lite.join(".probe"));
            if r.is_err() {
                assert!(m.join("romfs/Data/Table.bin.zs.lspatch").exists(), "moved back");
                assert!(m.join("romfslite/data/TABLE.bin.zs.LsPatch").exists());
            }
        }
        let (r, text) = b.run(&["asset", "diff", "--mod", &md]);
        assert!(r.is_ok() && text.contains("romfslite/data/TABLE.bin.zs.LsPatch"), "{text}");
        assert!(!m.join("romfs/Data/Table.bin.zs.lspatch").exists());
        assert!(!m.join("romfslite/data/TABLE.bin.zs.LsPatch").exists(), "the loader's match, any case: removed too");
        // (a work tree whose index git cannot read: refused, not taken as nothing tracked)
        let git = |args: &[&str]| std::process::Command::new("git").args(args).current_dir(&m).output();
        if git(&["init", "-q"]).is_ok_and(|o| o.status.success()) {
            std::fs::write(m.join(".git/index"), b"not an index").unwrap();
            let (r, _) = b.run(&["asset", "extract", "UI/Plain.txt", "--mod", &md]);
            assert!(r.is_err_and(|e| e.to_string().contains("git ls-files failed")));
        }
    }

    #[test]
    fn a_repository_git_rejects_is_refused_not_taken_as_none() {
        let (v, b, m) = setup("asset-git-rejects");
        let md = m.to_string_lossy().into_owned();
        let git = |args: &[&str]| std::process::Command::new("git").args(args).current_dir(&m).output();
        if !git(&["init", "-q"]).is_ok_and(|o| o.status.success()) {
            return; // (no git here)
        }
        v.write("mod/extracted-assets/UI/Plain.txt", "committed by mistake");
        assert!(git(&["add", "-f", "extracted-assets/UI/Plain.txt"]).unwrap().status.success());
        // (a repository git refuses to read, as it does one of another owner: rev-parse fails in it)
        assert!(git(&["config", "core.repositoryformatversion", "99"]).unwrap().status.success());
        assert!(!git(&["rev-parse", "--is-inside-work-tree"]).unwrap().status.success());
        let (r, _) = b.run(&["asset", "extract", "UI/Plain.txt", "--force", "--mod", &md]);
        assert!(r.is_err_and(|e| e.to_string().contains("git cannot read the repository")));
        assert_eq!(std::fs::read(m.join("extracted-assets/UI/Plain.txt")).unwrap(), b"committed by mistake");
    }

    #[test]
    fn reverting_never_writes_over_a_file_at_the_aside_name() {
        let (v, b, m) = setup("asset-revert-aside");
        let md = m.to_string_lossy().into_owned();
        let mut e = table();
        e[0] = b'Q';
        v.write("mod/romfs/Data/Table.bin.zs.lspatch", content::binpatch::make(&table(), &e).unwrap());
        v.write("mod/extracted-assets/Data/Table.bin", table());
        // (the names an aside takes, this one's and the one before it: the test runs in this process)
        let pid = std::process::id();
        let backups = [
            format!("romfs/Data/.Table.bin.zs.lspatch.{pid}.0.removed"),
            format!("romfs/Data/.Table.bin.zs.lspatch.{pid}.removed"),
        ]
        .map(|n| m.join(n));
        for backup in &backups {
            std::fs::write(backup, b"the author's").unwrap();
        }
        let (r, text) = b.run(&["asset", "diff", "--mod", &md]);
        assert!(r.is_ok(), "{text}");
        assert!(!m.join("romfs/Data/Table.bin.zs.lspatch").exists());
        for backup in &backups {
            assert_eq!(std::fs::read(backup).unwrap(), b"the author's");
        }
    }

    #[cfg(unix)]
    #[test]
    fn a_patch_folder_that_cannot_be_read_is_an_error_not_no_patch() {
        use std::os::unix::fs::PermissionsExt as _;
        let (v, b, m) = setup("asset-revert-unreadable");
        let md = m.to_string_lossy().into_owned();
        let mut e = table();
        e[0] = b'Q';
        let p = content::binpatch::make(&table(), &e).unwrap();
        v.write("mod/romfs/Data/Table.bin.zs.lspatch", &p);
        v.write("mod/romfslite/data/sub/x.txt", "x");
        v.write("mod/extracted-assets/Data/Table.bin", table());
        let sub = m.join("romfslite/data/sub");
        std::fs::set_permissions(&sub, std::fs::Permissions::from_mode(0o000)).unwrap();
        let readable = std::fs::read_dir(&sub).is_ok(); // (root reads it anyway)
        let (r, _) = b.run(&["asset", "diff", "--mod", &md]);
        std::fs::set_permissions(&sub, std::fs::Permissions::from_mode(0o755)).unwrap();
        if !readable {
            assert!(r.is_err());
            assert!(m.join("romfs/Data/Table.bin.zs.lspatch").exists(), "nothing removed");
        }
    }

    #[cfg(unix)]
    #[test]
    fn extracting_never_follows_a_link_out_of_extracted_assets() {
        let (v, b, m) = setup("asset-links");
        let md = m.to_string_lossy().into_owned();
        v.write("mod/src/Plain.txt", "the author's tracked file");
        v.write("elsewhere/keep.txt", "x");
        // (a folder inside it a link to the mod's tracked sources)
        std::fs::create_dir_all(m.join("extracted-assets")).unwrap();
        std::os::unix::fs::symlink(m.join("src"), m.join("extracted-assets/UI")).unwrap();
        let (r, _) = b.run(&["asset", "extract", "UI/Plain.txt", "--force", "--mod", &md]);
        assert!(r.is_err_and(|e| e.to_string().contains("a link")));
        assert_eq!(std::fs::read(m.join("src/Plain.txt")).unwrap(), b"the author's tracked file");
        // (extracted-assets/ itself a link)
        std::fs::remove_file(m.join("extracted-assets/UI")).unwrap();
        std::fs::remove_dir_all(m.join("extracted-assets")).unwrap();
        std::os::unix::fs::symlink(v.path().join("elsewhere"), m.join("extracted-assets")).unwrap();
        let (r, _) = b.run(&["asset", "extract", "UI/Plain.txt", "--force", "--mod", &md]);
        assert!(r.is_err_and(|e| e.to_string().contains("a link")));
        assert!(!v.path().join("elsewhere/.gitignore").exists() && !v.path().join("elsewhere/UI").exists());
    }

    #[test]
    fn moving_aside_takes_the_next_name_never_one_taken() {
        let v = Scratch::new("asset-move-aside");
        let p = v.write("d/a.lspatch", "patch");
        let pid = std::process::id();
        let taken = v.write(&format!("d/.a.lspatch.{pid}.0.removed"), "the author's");
        let to = super::move_aside(&p, "a.lspatch").unwrap();
        assert_eq!(to, v.path().join(format!("d/.a.lspatch.{pid}.1.removed")));
        assert!(!p.exists());
        assert_eq!(std::fs::read(&to).unwrap(), b"patch");
        assert_eq!(std::fs::read(&taken).unwrap(), b"the author's");
    }

    #[test]
    fn moving_aside_renames_where_the_file_system_makes_no_hard_links() {
        let v = Scratch::new("asset-move-aside-fat");
        let p = v.write("d/a.lspatch", "patch");
        let pid = std::process::id();
        let taken = v.write(&format!("d/.a.lspatch.{pid}.0.removed"), "the author's");
        let no_links = |_: &std::path::Path, _: &std::path::Path| {
            Err(std::io::Error::new(std::io::ErrorKind::Unsupported, "no hard links (FAT)"))
        };
        // (a stand-in for the no-replace rename, so the test needs no file system that has the flag)
        let no_replace = |from: &std::path::Path, to: &std::path::Path| {
            if std::fs::symlink_metadata(to).is_ok() {
                return Err(std::io::Error::from(std::io::ErrorKind::AlreadyExists));
            }
            std::fs::rename(from, to)
        };
        let to = super::move_aside_with(&p, "a.lspatch", no_links, no_replace).unwrap();
        assert_eq!(to, v.path().join(format!("d/.a.lspatch.{pid}.1.removed")));
        assert!(!p.exists());
        assert_eq!(std::fs::read(&to).unwrap(), b"patch");
        assert_eq!(std::fs::read(&taken).unwrap(), b"the author's");
        std::fs::rename(&to, &p).unwrap();
        assert_eq!(std::fs::read(&p).unwrap(), b"patch");
    }

    #[cfg(any(target_os = "linux", target_os = "macos", windows))]
    #[test]
    fn the_no_replace_rename_never_replaces_a_file() {
        let v = Scratch::new("asset-noreplace");
        let a = v.write("d/a", "a");
        let b = v.write("d/b", "the author's");
        match super::rename_noreplace(&a, &b) {
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {}
            Err(e) if e.raw_os_error() == Some(libc_einval()) => return, // (a file system without the flag)
            other => panic!("{other:?}"),
        }
        assert_eq!(std::fs::read(&b).unwrap(), b"the author's");
        assert_eq!(std::fs::read(&a).unwrap(), b"a");
        super::rename_noreplace(&a, &v.path().join("d/c")).unwrap();
        assert!(!a.exists());
    }

    #[cfg(unix)]
    fn libc_einval() -> i32 {
        libc::EINVAL
    }
    #[cfg(not(unix))]
    fn libc_einval() -> i32 {
        -1
    }

    #[test]
    fn without_hard_links_or_a_no_replace_rename_the_file_is_left() {
        let v = Scratch::new("asset-move-aside-none");
        let p = v.write("d/a.lspatch", "patch");
        let unsupported = |_: &std::path::Path, _: &std::path::Path| {
            Err(std::io::Error::new(std::io::ErrorKind::Unsupported, "not here"))
        };
        assert!(super::move_aside_with(&p, "a.lspatch", unsupported, unsupported).is_err());
        assert_eq!(std::fs::read(&p).unwrap(), b"patch");
        let names: Vec<_> = std::fs::read_dir(v.path().join("d")).unwrap().flatten().collect();
        assert_eq!(names.len(), 1, "no aside name made");
    }

    #[test]
    fn a_failed_revert_names_each_patch_it_could_not_put_back() {
        let (v, _, m) = setup("asset-revert-report");
        let one = v.write("mod/romfs/a.lspatch", "1");
        let two = v.write("mod/romfslite/a.lspatch", "2");
        let md = super::Mod { dir: m.clone() };
        let aside = |p: &std::path::Path, name: &str| {
            if p == two { Err(std::io::Error::other("busy")) } else { super::move_aside(p, name) }
        };
        let stuck = |_: &std::path::Path, _: &std::path::Path| Err(std::io::Error::other("taken"));
        let e = md.remove_all_with(&[one.clone(), two.clone()], aside, stuck).unwrap_err().to_string();
        assert!(e.contains("romfs/a.lspatch is left as romfs/.a.lspatch.") && e.contains("not applied"), "{e}");
        assert!(!e.contains("no patch of it was removed"), "{e}");
        // (put back: the report says none was removed, and it is so)
        std::fs::remove_dir_all(m.join("romfs")).unwrap();
        let one = v.write("mod/romfs/a.lspatch", "1");
        let e = md.remove_all(&[one.clone(), v.path().join("mod/romfslite/missing.lspatch")]).unwrap_err().to_string();
        assert!(e.contains("no patch of it was removed"), "{e}");
        assert_eq!(std::fs::read(&one).unwrap(), b"1");
    }
}
