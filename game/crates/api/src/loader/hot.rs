//! Hot reload's rebuild of the RomFS layers while the game runs (the C's `hos_mods_hot` and `hot_layers` in
//! `host/mods.c`; docs/modding/dev.md, "Files, content and patches"). The watch ([`crate::watch`]) hands the
//! folders whose served files changed (a mod's `romfs/`, `patches/`, or anything of one with a content module) to
//! [`Loader::hot_layers`] at the frame's end:
//!
//! 1. a changed mod with a content module has its stage run again ([`LayersHost::stage`], `Loader::content_stage_one`):
//!    its plan is taken from the cache when its scripts are the same, and its outputs are made again only where they
//!    changed; its declarations replace its old ones in the runtime's services;
//! 2. every layer is added again into a new table beside the live one ([`content::layers::Layers::rebuild`]) and the
//!    merged-file step run over it, as at the start: what is the same is found made in `modcache/`;
//! 3. each path whose served file differs ([`content::layers::Builder::changes`]) is served anew from its next load,
//!    unless it needs a larger entry in the resource size table than the table the game read at the start (it reads it
//!    once): that path keeps its old file until the next start ([`content::layers::Builder::keep`]);
//! 4. when content modules were staged anew and the rebuild holds any path back (or fails), nothing of the reload is
//!    published, no file either: a file that fits may be one a module below read, whose declarations would then be of
//!    the file as it was. The content stage is put back whole to what it was before the reload ([`Staged`]: each
//!    module's outputs and declarations) and the layers stay as they are. The reload waits for the next start, which is
//!    offered, and its modules are staged again at the next reload (`Loader::content_waits`). A reload that holds
//!    nothing publishes all of it;
//! 5. the new table is published, and when a path served anew was opened by the game since it started, the change is
//!    noted as one that may need a restart to show ([`crate::services::restart_note`]).
//!
//! A mod of data alone switched, added or removed while the game runs ([`Loader::hot_files`]) rebuilds them the same
//! way, all or nothing: one whose files the size table has no room for is not served at all until the next start. A
//! path whose served file left, with only a larger one under it, is served as the game's own until then. A switch
//! that changes a file a content module below the mod read waits for the next start ([`Wait::Reads`]): a mod turned on
//! is not served, and a mod turned off stays served (the layers stay as they are, other switches waiting with it),
//! since that module's declarations were made of the file as it was; a module that read more files than a plan keeps
//! counts as having read every one, so every switch above it waits. No module is run again for a switch.
//!
//! Otherwise the layers are the start's order and switches: once the Mods tab moved a mod, or switched one that waits
//! for a start (the menu's restart question), a change waits for the next start. The game's parts (its layers, RomFS, size table and content stage)
//! are given by the game side ([`Loader::set_layers_host`]); without them a change waits for the next start too.
//!
//! The build, the size table's check and the publish run on a thread of their own (`lsmod-layers`,
//! [`LayersHost::threaded`]), as they take long enough to be felt as a hitch. The main thread takes what they read of
//! the rows ([`Job`]), runs a changed content module's stage itself, and takes in the outcome at a later frame's
//! [`Loader::rebuild_poll`]. One rebuild runs at a time: what changes meanwhile is looked at once it is in.

use std::collections::BTreeSet;
use std::path::PathBuf;
use std::sync::{Arc, Mutex, PoisonError};
use std::thread::JoinHandle;

use super::view::{PassPatches, StageView};
use super::{LayerSource, Loader, NO_ROOM, SharedArchives, build_layers, log, same_path};
use crate::call::ModId;
use crate::disk::Disk;
use crate::services::Services;

/// Lines of paths changed the log names, a rebuild.
const HOT_LINES: usize = 16;

/// Why a switched mod's files wait for the next start.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Wait {
    /// A file of it needs a larger entry in the resource size table than the game read.
    NoRoom,
    /// The layers are the start's while the list's order or a waiting switch differs: applies once it does not.
    Held,
    /// The layers could not be built.
    Failed,
    /// A switch made with it changes a file a content module below read: what the module declared was made of the
    /// file as it was.
    Reads,
}

impl Wait {
    pub(super) fn note(self) -> &'static str {
        match self {
            Wait::NoRoom => NO_ROOM,
            Wait::Held => "Applies at the next start: the mods' order or switches changed since this one.",
            Wait::Failed => "Applies at the next start: the game's files could not be built again (the log says why).",
            Wait::Reads => {
                "Applies at the next start: a switch changes a game file a content module read (the log says which)."
            }
        }
    }
}

/// The content stage as a hot reload found it, before its modules were staged anew: each staged module's outputs'
/// folder and what its row says of it, and every module's declarations. Put back whole when the reload's rebuild holds
/// a path back or fails.
pub(super) struct Staged {
    outs: Vec<(String, Option<PathBuf>, String)>,
    kept: Vec<(ModId, content::plan::Content)>,
}

/// A path held back and the file it would have served: that file's path, size and time.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct Held {
    key: String,
    file: Option<(PathBuf, u64, u64)>,
}

/// What a rebuild is for, which says what it does with a path it cannot serve.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Rebuild {
    /// A mod's files edited: the path keeps its old file.
    Edit,
    /// A mod's files edited, with content modules staged anew: nothing is published when a path would be held
    /// (`Inputs::edit`).
    Staged,
    /// Mods added: nothing is published when a path would be held that was not, or another file of it.
    Whole,
    /// Mods left: a path newly held was theirs, and is the game's own.
    Leaving,
}

/// What a rebuild of the layers while the game runs needs of the game (`longshot-game`'s).
pub trait LayersHost: Send + Sync {
    /// The layers the game's opens read.
    fn layers(&self) -> &content::layers::Layers;
    /// The player's game and the host's files.
    fn rom(&self) -> &dyn content::merge::Rom;
    /// [`LayersHost::rom`], shared: what the content stage's view reads (the check of a switch against what a content
    /// module read).
    fn stage_rom(&self) -> Arc<dyn content::merge::Rom>;
    /// The host's sizes, for the resource size table's check.
    fn sizes(&self) -> Option<&dyn content::restbl::SizeHost>;
    /// The content stage run again for the mod `id` (`Loader::content_stage_one`, on services of the stage's own):
    /// whether its content was added.
    fn stage(&self, loader: &mut Loader, id: &str) -> bool;
    /// Whether a rebuild runs on a thread of its own (the game's): else where it is asked, as the tests' hosts do.
    fn threaded(&self) -> bool {
        false
    }
}

/// What a rebuild reads, owned: taken on the main thread.
struct Inputs {
    host: Arc<dyn LayersHost>,
    disk: Arc<dyn Disk>,
    cache_dir: PathBuf,
    sources: Vec<LayerSource>,
    start_sizes: Option<Option<Vec<u8>>>,
    /// (tests) The changed paths held back, by their path under the RomFS, in place of the size table's check.
    #[cfg(test)]
    hold_only: Option<Vec<String>>,
}

/// What the layers serve, which a rebuild starts from and leaves changed.
#[derive(Default)]
struct Serving {
    from: Vec<String>,
    held: Vec<Held>,
    reverted: Vec<String>,
    /// The archives served as one of several mods' copies: a held path's stay what they were.
    archives: SharedArchives,
    /// The mods' new actors the layers leave out.
    not_added: BTreeSet<String>,
}

/// What a job is for.
enum What {
    /// Mods' files edited: the changed content modules' declarations, the session's once the new layers are published,
    /// and whether content modules were staged anew (then the reload is all or nothing).
    Edit { names: String, declared: Vec<(ModId, Option<content::plan::Content>)>, staged: bool },
    /// The switched mods whose files are to be served are `want`, no longer what the layers serve.
    Switched { want: Vec<String> },
}

/// A rebuild's work, all it does off the main thread.
struct Job {
    inputs: Inputs,
    serving: Serving,
    what: What,
}

/// What came of a job, for the main thread to take in.
#[derive(Default)]
struct Done {
    serving: Serving,
    /// Paths served anew, of every rebuild the job made.
    served: usize,
    /// Of them, those the game had opened, and the first's name.
    loaded: u32,
    first: Option<String>,
    /// Mods that wait for the next start, and why.
    defer: Vec<(String, Wait)>,
    /// An edit's paths served anew, `None` when nothing was rebuilt.
    edit: Option<usize>,
    declared: Vec<(ModId, Option<content::plan::Content>)>,
    /// The content modules staged anew wait for the next start: nothing they staged was published.
    staged_waits: bool,
    ms: i64,
}

/// A job under way on its thread.
pub(super) struct Running {
    thread: JoinHandle<Done>,
    /// The switched mods with files when it started, and those it was to add (said to wait, should it die).
    wanted: Vec<String>,
    added: Vec<String>,
    /// The main thread's time so far.
    main_ns: i64,
}

impl std::fmt::Debug for Running {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Running").field("wanted", &self.wanted).finish_non_exhaustive()
    }
}

impl Job {
    fn run(self) -> Done {
        let t0 = host_sys::time::now_ns();
        let Job { inputs, mut serving, what } = self;
        let mut done = Done::default();
        match what {
            What::Edit { names, declared, staged } => {
                let (edit, waits) = inputs.edit(&mut serving, &mut done, &names, staged);
                done.edit = edit;
                done.staged_waits = waits;
                if !waits {
                    done.declared = declared;
                }
            }
            What::Switched { want } => inputs.switch(&mut serving, &mut done, &want),
        }
        done.serving = serving;
        done.ms = (host_sys::time::now_ns() - t0) / 1_000_000;
        done
    }
}

impl Inputs {
    /// The layers built again for the switched mods `want`: at once for all of it, and else without what left and then
    /// with each that came by itself, all or nothing: one with a file the running game has no room for stays out whole.
    fn switch(&self, serving: &mut Serving, done: &mut Done, want: &[String]) {
        let added: Vec<String> = want.iter().filter(|id| !serving.from.contains(id)).cloned().collect();
        let kept: Vec<String> = serving.from.iter().filter(|id| want.contains(id)).cloned().collect();
        let removed = kept.len() != serving.from.len();
        let before = serving.from.clone();
        if added.len() + usize::from(removed) > 1 {
            serving.from = want.to_vec();
            if self.rebuild(serving, done, "mods switched", Rebuild::Whole, &self.sources).is_ok() {
                return;
            }
        }
        serving.from = kept;
        let left = if removed {
            self.rebuild(serving, done, "mods switched off", Rebuild::Leaving, &self.sources).map(|_| ())
        } else {
            Ok(())
        };
        match left {
            Ok(()) => {
                for id in added {
                    serving.from.push(id.clone());
                    if let Err(why) = self.rebuild(serving, done, &id, Rebuild::Whole, &self.sources) {
                        serving.from.pop();
                        done.defer.push((id, why));
                    }
                }
            }
            Err(why) => {
                serving.from = before;
                done.defer.extend(added.into_iter().map(|id| (id, why)));
            }
        }
    }

    /// An edit's rebuild. With content modules staged anew (`staged`), all or nothing: when a path would be held,
    /// nothing is published, no file either (one that fits may be what a module below read), and the modules wait for
    /// the next start. Its paths served anew, and whether the modules staged anew wait.
    fn edit(&self, serving: &mut Serving, done: &mut Done, names: &str, staged: bool) -> (Option<usize>, bool) {
        if !staged {
            return (self.rebuild(serving, done, names, Rebuild::Edit, &self.sources).ok(), false);
        }
        match self.rebuild(serving, done, names, Rebuild::Staged, &self.sources) {
            Ok(served) => (Some(served), false),
            Err(_) => (None, true),
        }
    }

    fn rebuild(
        &self,
        serving: &mut Serving,
        done: &mut Done,
        names: &str,
        mode: Rebuild,
        sources: &[LayerSource],
    ) -> Result<usize, Wait> {
        let t0 = host_sys::time::now_ns();
        let host = self.host.as_ref();
        let disk = self.disk.as_ref();
        let mut b = match host.layers().rebuild() {
            Ok(b) => b,
            Err(e) => {
                log(&format!(
                    "mods: hot reload: {names}: files changed, and the layers cannot be rebuilt now ({e}): they apply \
                     at the next start"
                ));
                return Err(Wait::Failed);
            }
        };
        let (_, _, merged, mut archives) =
            build_layers(disk, &self.cache_dir, sources, Some(&serving.from), &mut b, Some(host.rom()));
        let changes = b.changes();
        let held: Vec<Held> = self
            .held_back(&b, &changes)
            .into_iter()
            .map(|key| {
                let file = b.find(&key).and_then(|e| {
                    let made = e.made().map(|m| (m.to_owned(), 0, 0));
                    made.or_else(|| e.top().map(|t| (t.host.clone(), t.size, t.mtime)))
                });
                Held { key, file }
            })
            .collect();
        if mode == Rebuild::Staged
            && let Some(h) = held.first()
        {
            let rel = changes.iter().find(|c| c.key == h.key).map_or(h.key.as_str(), |c| c.rel.as_str());
            log(&format!(
                "mods: hot reload: {names}: {rel} needs more room than the game has for it: this reload, its content \
                 modules' changes and its files, waits for the next start"
            ));
            return Err(Wait::NoRoom);
        }
        if mode == Rebuild::Whole
            && let Some(h) = held.iter().find(|h| !serving.held.contains(h))
        {
            log(&format!(
                "mods: {names}: {} needs a larger entry in the resource size table than the game read at the start: \
                 nothing of it is served until the next start",
                h.key
            ));
            return Err(Wait::NoRoom);
        }
        // (a path keeps the file served before, unless that file is gone or its mod just left: then the game's own. The
        // archive made of several mods' copies there, if any, goes with the file served)
        let mut reverted = Vec::new();
        for Held { key, .. } in &held {
            let was = changes.iter().find(|c| c.key == *key).and_then(|c| c.was.as_deref());
            let gone = was.is_some_and(|p| disk.kind(p).is_none());
            let left = mode == Rebuild::Leaving && was.is_some() && !serving.held.iter().any(|h| h.key == *key);
            archives.remove(key);
            if gone || left || serving.reverted.contains(key) {
                b.drop_to_game(key);
                reverted.push(key.clone());
            } else {
                b.keep(key);
                if let Some(copies) = serving.archives.get(key) {
                    archives.insert(key.clone(), copies.clone());
                }
            }
        }
        let mut served = 0usize;
        let mut lines = 0;
        for c in &changes {
            if held.iter().any(|h| h.key == c.key) {
                if lines < HOT_LINES {
                    let what = if reverted.contains(&c.key) { "the game's own file is" } else { "its old bytes are" };
                    log(&format!(
                        "mods: hot reload: {} changed, and needs a larger entry in the resource size table than the game \
                         read at the start: {what} served until the next start",
                        c.rel
                    ));
                }
                lines += 1;
                continue;
            }
            // (noted: a path served anew that the game had opened)
            if host.layers().opened(&c.key) || c.whole_folder {
                done.loaded += 1;
                done.first.get_or_insert_with(|| c.rel.clone());
            }
            if lines < HOT_LINES {
                let what = if c.now.is_some() && !c.is_dir { "served anew" } else { "the game's own file" };
                log(&format!("mods: hot reload: {} changed: {what} from its next load", c.rel));
            }
            lines += 1;
            served += 1;
        }
        if lines > HOT_LINES {
            log(&format!("mods: hot reload: and {} more paths changed", lines - HOT_LINES));
        }
        b.publish();
        let held_count = held.len();
        serving.held = held;
        serving.reverted = reverted;
        serving.archives = archives;
        serving.not_added = merged.map(|m| m.not_added).unwrap_or_default();
        done.served += served;
        log(&format!(
            "mods: hot reload: {names}: rebuilt while the game runs, {served} paths served anew from their next load, \
             {} held to the next start, {} ms",
            held_count,
            (host_sys::time::now_ns() - t0) / 1_000_000
        ));
        Ok(served)
    }

    /// The changed paths that need a larger entry in the resource size table than the one the game read at the start
    /// (the C's `hot_fits`): the table fitted to the new layers ([`content::restbl::fit`]) against the start's, entry
    /// by entry. None when the start fitted no table (no size table read: nothing to hold to). When the tables cannot
    /// be read or fitted, every changed file (said in the log): the check fails closed.
    fn held_back(&self, b: &content::layers::Builder<'_>, changes: &[content::layers::Change]) -> Vec<String> {
        let files = || changes.iter().filter(|c| c.now.is_some() && !c.is_dir);
        #[cfg(test)]
        if let Some(only) = &self.hold_only {
            return files().filter(|c| only.contains(&c.rel)).map(|c| c.key.clone()).collect();
        }
        let Some(start) = &self.start_sizes else { return Vec::new() };
        let all = |why: &str| {
            log(&format!(
                "mods: hot reload: the resource size table cannot be checked ({why}): every changed file is held to the \
                 next start"
            ));
            files().map(|c| c.key.clone()).collect()
        };
        let Some(sizes) = self.host.sizes() else { return all("the host has no sizes") };
        let fit = match content::restbl::fit(b.table(), sizes) {
            Ok(Some(fit)) => fit,
            Ok(None) => return Vec::new(), // (the layers serve no file: nothing to hold)
            Err(e) => return all(&format!("it cannot be fitted: {e}")),
        };
        // (nothing raised over the game's table: every file fits what the start served, which is at least it)
        let Some(table) = fit.table.as_deref() else { return Vec::new() };
        let Ok(new) = content::restbl::Restbl::parse(table) else { return all("the fitted table does not parse") };
        let start = match start {
            Some(t) => content::restbl::Restbl::parse(t).ok(),
            None => sizes
                .game_table()
                .and_then(|rel| sizes.game_zs(&rel))
                .and_then(|raw| content::restbl::Restbl::parse(&raw).ok()),
        };
        let Some(start) = start else { return all("the start's table cannot be read") };
        files()
            .filter(|c| {
                let k = content::restbl::key(&c.rel);
                new.get(k).is_some_and(|n| start.get(k).is_none_or(|s| n > s))
            })
            .map(|c| c.key.clone())
            .collect()
    }
}

impl Loader {
    /// What hot reload's rebuild of the layers needs of the game: set before [`Loader::start`] (`game_init`'s).
    pub fn set_layers_host(&mut self, host: Box<dyn LayersHost>) {
        self.layers_host = Some(Arc::from(host));
    }

    /// The layers rebuilt for a change in the folders `roots` (see the module's doc). With a host that rebuilds where
    /// asked, how many paths are served anew. `None` when nothing was rebuilt (it waits for the next start, said in
    /// the log), and when the rebuild runs, or waits to run, off the game's thread.
    pub fn hot_layers(&mut self, services: &mut Services, roots: &[PathBuf]) -> Option<usize> {
        if self.rebuilding.is_some() {
            for root in roots {
                if !self.edits_waiting.contains(root) {
                    self.edits_waiting.push(root.clone());
                }
            }
            return None;
        }
        let t0 = host_sys::time::now_ns();
        let rows: Vec<usize> = (0..self.rows.len())
            .filter(|&i| self.loads(&self.rows[i].id) && roots.iter().any(|r| same_path(&self.rows[i].path, r)))
            .collect();
        let names: Vec<&str> = rows.iter().map(|&i| self.rows[i].id.as_str()).collect();
        let names = if names.is_empty() { "a mod".to_owned() } else { names.join(", ") };
        if self.layers_changed() {
            log(&format!(
                "mods: hot reload: {names}: files changed, but the Mods tab's order or switches changed since the start: \
                 they apply at the next start"
            ));
            if let Some(host) = self.layers_host.clone() {
                self.drop_gone(host.as_ref());
            }
            return None;
        }
        let Some(host) = self.layers_host.clone() else {
            log(&format!("mods: hot reload: {names}: files changed: they apply at the next start"));
            return None;
        };
        // (each changed mod's content module, run again or its plan kept, here: it needs the loader. Its declarations are
        // the session's once the new layers are published, so scripts never look up outputs the old layers do not serve.
        // The content modules below the first changed mod too: one that read a file a change above it touched runs
        // again, the others' plans are kept, a check of what they read; docs/modding/content.md#reading-the-games-data.
        // One pass in the list's order, so each module reads the outputs of the modules above it as staged anew)
        // (and the modules whose stage waits since a reload that held a path: staged again. The stage as it was is
        // kept, to be put back whole should this rebuild hold a path too)
        let mut declared = Vec::new();
        let waiting = self.content_waits.iter().filter_map(|id| self.row(id)).min();
        let first = rows.iter().copied().chain(waiting).min().unwrap_or(self.rows.len());
        let mut before = Staged { outs: Vec::new(), kept: self.content_kept.clone() };
        self.view_pass = Some(Arc::default());
        for i in first..self.rows.len() {
            let id = self.rows[i].id.clone();
            if !self.loads(&id) || !self.manifest(&id).is_some_and(|m| m.content.is_some()) {
                continue;
            }
            let mid = ModId::new(id.as_str());
            let r = &self.rows[i];
            before.outs.push((id.to_string(), r.content_out.clone(), r.content_note.clone()));
            if host.stage(self, &id) {
                let kept = self.content_kept.iter().find(|(k, _)| k == &mid).map(|(_, c)| c.clone());
                declared.push((mid, kept));
            } else {
                // (its module failed, or its outputs cannot be made: nothing of its content is served any more, unless
                // the rebuild holds a path: then all of the stage is put back)
                self.rows[i].content_out = None;
                self.content_kept.retain(|(k, _)| k != &mid);
                declared.push((mid, None));
            }
        }
        self.view_pass = None;
        let staged = !before.outs.is_empty();
        self.staged_before = Some(before);
        self.run_job(services, host, What::Edit { names, declared, staged }, Vec::new(), t0)
    }

    /// The frame's look, after anything changed: what waited for the layers to be free tried again, the layers built
    /// again when the switched mods with files are others than theirs, and what they still serve noted.
    pub(super) fn files_frame(&mut self, services: &mut Services) {
        if self.layers_host.is_some()
            && self.rows.iter().any(|r| r.deferred == Some(Wait::Held))
            && !self.layers_changed()
        {
            for r in &mut self.rows {
                r.deferred = r.deferred.filter(|w| *w != Wait::Held);
            }
        }
        self.hot_files(services);
        self.note_stale();
    }

    /// The mods still served that are off or gone. Not while a rebuild runs: what they are served is not known yet.
    fn note_stale(&mut self) {
        if self.rebuilding.is_none() {
            let want = self.files_sources();
            self.stale_files = self.files_from.iter().filter(|id| !want.contains(id)).cloned().collect();
        }
    }

    /// A rebuild when the switched mods whose files are to be served are others than the layers' ([`Inputs::switch`]).
    fn hot_files(&mut self, services: &mut Services) {
        if self.rebuilding.is_some() {
            return; // (looked at again once it is in)
        }
        let t0 = host_sys::time::now_ns();
        let want = self.files_sources();
        let added: Vec<String> = want.iter().filter(|id| !self.files_from.contains(id)).cloned().collect();
        if added.is_empty() && self.files_from.iter().all(|id| want.contains(id)) {
            return;
        }
        let host = match self.layers_host.clone() {
            Some(host) if !self.layers_changed() => host,
            host => {
                // (the layers stay as they are, but for files that are gone: `files_from` says what they serve)
                let off: Vec<(String, bool)> = (self.files_from.iter().filter(|id| !want.contains(id)))
                    .map(|id| (id.clone(), self.row(id).is_none_or(|i| self.rows[i].gone)))
                    .collect();
                if let Some(host) = host
                    && off != self.swept
                {
                    self.swept = off;
                    self.drop_gone(host.as_ref());
                }
                for id in &added {
                    self.defer(id, Wait::Held);
                }
                return;
            }
        };
        let Some((want, added)) = self.switch_reads(host.as_ref(), want, added) else { return };
        if added.is_empty() && self.files_from.iter().all(|id| want.contains(id)) {
            return;
        }
        self.run_job(services, host, What::Switched { want }, added, t0);
    }

    /// The switch to `want` (`added` the mods turned on) checked against what the content modules read: a mod turned on
    /// whose files change a file a module below it read waits for the next start ([`Wait::Reads`]); a mod turned off
    /// that does keeps the layers as they are, all of them, until then (`None`: nothing is rebuilt, the restart is
    /// offered), so no module's declarations disagree with the files served. What is left to switch otherwise.
    fn switch_reads(
        &mut self,
        host: &dyn LayersHost,
        mut want: Vec<String>,
        mut added: Vec<String>,
    ) -> Option<(Vec<String>, Vec<String>)> {
        let off: Vec<String> = self.files_from.iter().filter(|id| !want.contains(id)).cloned().collect();
        self.held_for_readers.retain(|id| off.contains(id));
        if let Some((id, reader, rel)) = off.iter().find_map(|id| self.read_below(host, id).map(|(r, t)| (id, r, t))) {
            if !self.held_for_readers.contains(id) {
                log(&format!(
                    "mods: {id}: switched off, and {reader}'s content module below it read {rel}, which it changes: \
                     the game's files stay as they are until the next start"
                ));
                self.held_for_readers.push(id.clone());
            }
            for id in &added {
                if self.row(id).is_some_and(|i| self.rows[i].deferred != Some(Wait::Reads)) {
                    self.defer(id, Wait::Reads);
                }
            }
            return None;
        }
        let waits: Vec<(String, String, String)> =
            added.iter().filter_map(|id| self.read_below(host, id).map(|(r, t)| (id.clone(), r, t))).collect();
        for (id, reader, rel) in waits {
            log(&format!(
                "mods: {id}: switched on, and {reader}'s content module below it read {rel}, which it changes: its \
                 files wait for the next start"
            ));
            self.defer(&id, Wait::Reads);
            want.retain(|w| *w != id);
            added.retain(|a| *a != id);
        }
        Some((want, added))
    }

    /// A content module below the mod `id` in the list that read a file `id`'s files change (a whole copy, an asset or
    /// a typed patch of it, or a new entry of a folder it listed), and what it read: its read set's hashes over the
    /// game with `id`'s layer alone and with none ([`StageView::identity`]: sizes, listings, patch texts, no game file
    /// read). One that read more files than a plan keeps has no read set: it counts as having read every file, so any
    /// mod above it changes what it read. The layers between them are not looked at: a mod between that serves the
    /// path over `id`'s still counts.
    fn read_below(&mut self, host: &dyn LayersHost, id: &str) -> Option<(String, String)> {
        let at = self.row(id)?;
        let below = |m: &ModId| self.row(m.as_str()).is_some_and(|k| k > at) && self.loads(m.as_str());
        if let Some((m, _)) = self.content_kept.iter().find(|(m, c)| c.reads_over() && below(m)) {
            let what = format!("more files than a plan keeps ({})", content::plan::READS);
            return Some((m.as_str().to_owned(), what));
        }
        let readers: Vec<(String, Vec<String>)> = self
            .content_kept
            .iter()
            .filter(|(m, c)| !c.reads().is_empty() && below(m))
            .map(|(m, c)| (m.as_str().to_owned(), c.reads().iter().map(|r| r.target.clone()).collect()))
            .collect();
        if readers.is_empty() {
            return None;
        }
        let source = self.row_source(at)?;
        let (rom, disk, pass) = (host.stage_rom(), Arc::clone(&self.cfg.disk), Arc::new(PassPatches::default()));
        let with = StageView::in_pass(Arc::clone(&rom), Arc::clone(&disk), &[source], Arc::clone(&pass));
        let without = StageView::in_pass(rom, disk, &[], pass);
        readers.into_iter().find_map(|(reader, reads)| {
            reads.into_iter().find(|t| with.identity(t) != without.identity(t)).map(|t| (reader, t))
        })
    }

    /// While the layers are held (the list's order or a waiting switch differs), a file of theirs that is no more (its
    /// mod's folder removed) is served as the game's own, so no open is given a path with nothing there. Only while no
    /// rebuild runs.
    fn drop_gone(&mut self, host: &dyn LayersHost) {
        let t0 = host_sys::time::now_ns();
        let Ok(mut b) = host.layers().rebuild() else { return };
        let disk = &self.cfg.disk;
        let gone = b.drop_gone(|p| disk.kind(p).is_none());
        if gone.is_empty() {
            return;
        }
        b.publish();
        log(&format!(
            "mods: hot reload: {} paths of removed files, or made with them ({} and others): the game's own files are \
             served, {} ms",
            gone.len(),
            gone[0].rel,
            (host_sys::time::now_ns() - t0) / 1_000_000
        ));
        let opened: Vec<&str> =
            gone.iter().filter(|c| host.layers().opened(&c.key) || c.whole_folder).map(|c| c.rel.as_str()).collect();
        if let Some(first) = opened.first() {
            self.restart_note.changed(u32::try_from(opened.len()).unwrap_or(u32::MAX), first);
        }
        for c in gone {
            self.archives.remove(&c.key);
            if !self.reverted.contains(&c.key) {
                self.reverted.push(c.key);
            }
        }
        self.textures_changed |= !self.textures_from.is_empty();
    }

    /// A job made of the loader's state now, and run: on its own thread for a threaded host, else here and taken in at
    /// once (an edit's paths served anew).
    fn run_job(
        &mut self,
        services: &mut Services,
        host: Arc<dyn LayersHost>,
        what: What,
        added: Vec<String>,
        t0: i64,
    ) -> Option<usize> {
        let threaded = host.threaded();
        let job = Job {
            inputs: Inputs {
                host,
                disk: Arc::clone(&self.cfg.disk),
                cache_dir: self.cfg.cache_dir.clone(),
                sources: self.layer_sources(),
                start_sizes: self.start_sizes.clone(),
                #[cfg(test)]
                hold_only: self.hold_only.clone(),
            },
            serving: Serving {
                from: self.files_from.clone(),
                held: self.held.clone(),
                reverted: self.reverted.clone(),
                archives: self.archives.clone(),
                not_added: self.not_added.clone(),
            },
            what,
        };
        if !threaded {
            let done = job.run();
            return self.take_in(services, done);
        }
        let wanted = self.files_sources();
        // (in a slot, so a thread that does not start leaves the job to be run here)
        let slot = Arc::new(Mutex::new(Some(job)));
        let theirs = Arc::clone(&slot);
        let spawned = std::thread::Builder::new().name("lsmod-layers".to_owned()).spawn(move || {
            let job = theirs.lock().unwrap_or_else(PoisonError::into_inner).take();
            job.map(Job::run).unwrap_or_default()
        });
        match spawned {
            Ok(thread) => {
                let main_ns = host_sys::time::now_ns() - t0;
                self.rebuilding = Some(Running { thread, wanted, added, main_ns });
                None
            }
            Err(e) => {
                log(&format!("mods: hot reload: no thread to rebuild on ({e}): rebuilt on the game's"));
                let job = slot.lock().unwrap_or_else(PoisonError::into_inner).take();
                job.and_then(|job| self.take_in(services, job.run()))
            }
        }
    }

    /// Whether a rebuild is under way off the game's thread.
    #[cfg(test)]
    pub(super) fn rebuild_runs(&self) -> bool {
        self.rebuilding.is_some()
    }

    /// Once a frame: a rebuild that ended taken in, and what changed while it ran looked at.
    pub(super) fn rebuild_poll(&mut self, services: &mut Services) {
        if !self.rebuilding.as_ref().is_some_and(|r| r.thread.is_finished()) {
            return;
        }
        let Some(Running { thread, wanted, added, main_ns }) = self.rebuilding.take() else { return };
        let t0 = host_sys::time::now_ns();
        // (switched while it ran: only then looked at again, so what it could not build is not tried over and over)
        let switched = self.files_sources() != wanted;
        match thread.join() {
            Ok(done) => {
                let ms = done.ms;
                self.take_in(services, done);
                log(&format!(
                    "mods: hot reload: rebuilt off the game's thread in {ms} ms, {} ms of work on it",
                    (main_ns + host_sys::time::now_ns() - t0) / 1_000_000
                ));
            }
            // (a build that unwinds: the game's own stops at a panic)
            Err(_) => {
                log("mods: hot reload: the rebuild's thread failed: its changes apply at the next start");
                if let Some(before) = self.staged_before.take() {
                    self.staged_put_back(before);
                }
                for id in &added {
                    self.defer(id, Wait::Failed);
                }
            }
        }
        if switched {
            self.hot_files(services);
        }
        if self.rebuilding.is_none() && !self.edits_waiting.is_empty() {
            let roots = std::mem::take(&mut self.edits_waiting);
            self.hot_layers(services, &roots);
        }
        self.note_stale();
    }

    /// A job's outcome taken in: what the layers serve now, the content declarations, the restart note, the mods
    /// that wait. An edit's paths served anew.
    fn take_in(&mut self, services: &mut Services, done: Done) -> Option<usize> {
        let Done { serving, served, loaded, first, defer, edit, declared, staged_waits, .. } = done;
        // (in the list's order)
        let mut from = serving.from;
        from.sort_by_key(|id| self.row(id).unwrap_or(usize::MAX));
        self.files_from = from;
        self.swept.clear();
        self.held = serving.held;
        self.reverted = serving.reverted;
        self.archives = serving.archives;
        self.not_added = serving.not_added;
        services.content_not_added(self.not_added.clone());
        // (a texture pack's numbers are those of the files served: worked out again over the new ones)
        self.textures_changed |= !self.textures_from.is_empty() && served > 0;
        for (mid, kept) in declared {
            match kept {
                Some(c) => services.content_added(&mid, c),
                None => services.content_forget(&mid),
            }
        }
        // (an edit's content stage: published, or put back whole to what the session's declarations were made of)
        if let Some(before) = self.staged_before.take() {
            if staged_waits {
                self.staged_put_back(before);
            } else {
                self.content_waits.clear();
            }
        }
        if let Some(rel) = first {
            self.restart_note.changed(loaded, &rel);
        }
        let want = self.files_sources();
        for (id, why) in defer {
            // (one switched off while it ran has nothing that waits)
            if want.contains(&id) {
                self.defer(&id, why);
            }
        }
        self.tab_dirty = true;
        edit
    }

    /// The content stage put back to what it was before a hot reload staged anew (`before`), its modules waiting for
    /// the next start (offered: [`Loader::changed`]) and staged again at the next reload.
    fn staged_put_back(&mut self, before: Staged) {
        let Staged { outs, kept } = before;
        self.content_kept = kept;
        for (id, out, note) in outs {
            if let Some(i) = self.row(&id) {
                self.rows[i].content_out = out;
                self.rows[i].content_note = note;
            }
            if !self.content_waits.contains(&id) {
                self.content_waits.push(id);
            }
        }
        self.tab_dirty = true;
    }

    fn defer(&mut self, id: &str, why: Wait) {
        if let Some(i) = self.row(id) {
            log(&format!("mods: {id}: its files apply at the next start"));
            self.rows[i].deferred = Some(why);
            self.tab_dirty = true;
        }
    }
}
