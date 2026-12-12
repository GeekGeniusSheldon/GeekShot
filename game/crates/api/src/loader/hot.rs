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
//! 4. the new table is published, and when a path served anew was opened by the game since it started, the change is
//!    noted as one that may need a restart to show ([`crate::services::restart_note`]).
//!
//! A mod of data alone switched, added or removed while the game runs ([`Loader::hot_files`]) rebuilds them the same
//! way, all or nothing: one whose files the size table has no room for is not served at all until the next start. A
//! path whose served file left, with only a larger one under it, is served as the game's own until then.
//!
//! Otherwise the layers are the start's order and switches: once the Mods tab moved a mod, or switched one that waits
//! for a start (the menu's restart question), a change waits for the next start. The game's parts (its layers, RomFS, size table and content stage)
//! are given by the game side ([`Loader::set_layers_host`]); without them a change waits for the next start too.
//!
//! The build, the size table's check and the publish run on a thread of their own (`lsmod-layers`,
//! [`LayersHost::threaded`]), as they take long enough to be felt as a hitch. The main thread takes what they read of
//! the rows ([`Job`]), runs a changed content module's stage itself, and takes in the outcome at a later frame's
//! [`Loader::rebuild_poll`]. One rebuild runs at a time: what changes meanwhile is looked at once it is in.

use std::path::PathBuf;
use std::sync::{Arc, Mutex, PoisonError};
use std::thread::JoinHandle;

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
}

impl Wait {
    pub(super) fn note(self) -> &'static str {
        match self {
            Wait::NoRoom => NO_ROOM,
            Wait::Held => "Applies at the next start: the mods' order or switches changed since this one.",
            Wait::Failed => "Applies at the next start: the game's files could not be built again (the log says why).",
        }
    }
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
}

/// What the layers serve, which a rebuild starts from and leaves changed.
#[derive(Default)]
struct Serving {
    from: Vec<String>,
    held: Vec<Held>,
    reverted: Vec<String>,
    /// The archives served as one of several mods' copies: a held path's stay what they were.
    archives: SharedArchives,
}

/// What a job is for.
enum What {
    /// Mods' files edited: the changed content modules' declarations, the session's once the new layers are published.
    Edit { names: String, declared: Vec<(ModId, Option<content::plan::Content>)> },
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
            What::Edit { names, declared } => {
                done.edit = inputs.rebuild(&mut serving, &mut done, &names, Rebuild::Edit).ok();
                if done.edit.is_some() {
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
            if self.rebuild(serving, done, "mods switched", Rebuild::Whole).is_ok() {
                return;
            }
        }
        serving.from = kept;
        let left = if removed {
            self.rebuild(serving, done, "mods switched off", Rebuild::Leaving).map(|_| ())
        } else {
            Ok(())
        };
        match left {
            Ok(()) => {
                for id in added {
                    serving.from.push(id.clone());
                    if let Err(why) = self.rebuild(serving, done, &id, Rebuild::Whole) {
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

    fn rebuild(&self, serving: &mut Serving, done: &mut Done, names: &str, mode: Rebuild) -> Result<usize, Wait> {
        let t0 = host_sys::time::now_ns();
        let host = self.host.as_ref();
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
        let disk = self.disk.as_ref();
        let (.., mut archives) =
            build_layers(disk, &self.cache_dir, &self.sources, Some(&serving.from), &mut b, Some(host.rom()));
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
        // the session's once the new layers are published, so scripts never look up outputs the old layers do not serve)
        let mut declared = Vec::new();
        for &i in &rows {
            let id = self.rows[i].id.clone();
            if !self.manifest(&id).is_some_and(|m| m.content.is_some()) {
                continue;
            }
            let mid = ModId::new(id.as_str());
            if host.stage(self, &id) {
                let kept = self.content_kept.iter().find(|(k, _)| k == &mid).map(|(_, c)| c.clone());
                declared.push((mid, kept));
            } else {
                // (its module failed, or its outputs cannot be made: nothing of its content is served any more)
                self.rows[i].content_out = None;
                declared.push((mid, None));
            }
        }
        self.run_job(services, host, What::Edit { names, declared }, Vec::new(), t0)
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
        self.run_job(services, host, What::Switched { want }, added, t0);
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
            },
            serving: Serving {
                from: self.files_from.clone(),
                held: self.held.clone(),
                reverted: self.reverted.clone(),
                archives: self.archives.clone(),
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
        let Done { serving, served, loaded, first, defer, edit, declared, .. } = done;
        // (in the list's order)
        let mut from = serving.from;
        from.sort_by_key(|id| self.row(id).unwrap_or(usize::MAX));
        self.files_from = from;
        self.swept.clear();
        self.held = serving.held;
        self.reverted = serving.reverted;
        self.archives = serving.archives;
        // (a texture pack's numbers are those of the files served: worked out again over the new ones)
        self.textures_changed |= !self.textures_from.is_empty() && served > 0;
        for (mid, kept) in declared {
            match kept {
                Some(c) => services.content_added(&mid, c),
                None => services.content_forget(&mid),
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

    fn defer(&mut self, id: &str, why: Wait) {
        if let Some(i) = self.row(id) {
            log(&format!("mods: {id}: its files apply at the next start"));
            self.rows[i].deferred = Some(why);
            self.tab_dirty = true;
        }
    }
}
