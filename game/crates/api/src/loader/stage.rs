//! The content stage (Modding API spec 6.2; the C's `host/modapi/content.c` and its caller in `host/mods.c`): each
//! loading mod's content module (mod.toml's `"content"`) run once while the game starts, before the game opens its
//! first file, in the list's order. `game_init` runs it ([`Loader::content_stage`]) between the loader's scan and the
//! layers' publish, on services of its own: the stage's runtimes are in the content context (no game, no frames, no
//! events), and the declarations it kept are given to the runtime's services at the first acquire phase
//! ([`Loader::start`], [`Services::content_added`]), so `owner/name:id` names resolve for the whole session.
//!
//! A mod's stage, in order: its grants checked as its script's start checks them (every permission it requires
//! granted: `content.add` or `content.patch` among them), [`Services::content_begin`], the module run
//! ([`ContentRunner`]), [`Services::content_end`]; then the outputs made ([`content::plan::Content::outputs`]) and
//! written. A module that fails adds nothing. Cached by content in the game folder's `modcache/content/`:
//!
//! - `plans/<key>.json`: the declarations (`plan.json`), by the content of the mod's script files and mod.toml, the
//!   other files' paths, sizes and times of writing (its data, which a JSON module or `longshot/files` reads), and the
//!   values of its settings marked `restart`: a start with the same ones runs no script, and its plan goes through
//!   [`Services::content_added`] as the module's own declarations would. Its first line says which Longshot and game
//!   build made it (`plan_stamp`): on another, what the module is told may differ (`has()`, the version, a read), so
//!   the module runs again and its plan takes the old one's place. A plan with saved flags is not taken while the
//!   mod lacks `save.flags` (the module runs again, and says why). A module that read the game's data at the call
//!   (`read.placementsSync`, `rowSync`, `mapParamSync`, `mapPagesSync`: the ordered view of the game with the changes
//!   of the mods above it, `super::view`) keeps what it read in its plan, each file with the hash of its inputs: the plan is taken only
//!   while each hashes the same, so a mod above that changed a file it read runs it again.
//! - `<key>/`: the outputs, by the plan, the game files they name and the mod's files they copy (size, last write):
//!   a start with the same ones writes nothing. [`Loader::publish_layers`] serves them as the mod's own files: its
//!   `romfs/` as its romfs folder, its `patches/` as its patches, its `packs/<name>.txt` as new packs
//!   (`content::merge`).
//!
//! A mod whose tree adds nodes has the game's tree schema made first (`modcache/ainb-schema.txt`,
//! [`content::merge::ainb_schema`]), once a run: its new packs' trees are checked by it.
//!
//! Hot reload runs one mod's stage again when its folder changes while the game runs ([`Loader::content_stage_one`]).
//!
//! With no mod that has a content module, nothing here runs (and `game_init` makes no services for it).

use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::Arc;

pub(super) use content::fnv::{SEED, mix, mix_str};
use content::merge::Rom;
use content::plan::{Content, Game, GameFiles, GameModel, GameSchedule, OutputFile};

use super::view::StageView;
use super::{Loader, RowKind, log, warn};
use crate::bindings::Permission;
use crate::call::ModId;
use crate::disk::EntryKind;
use crate::manifest::ModManifest;
use crate::perms::Grants;
use crate::script::{ContentModule, ContentRunner};
use crate::services::Services;
use crate::services::host::AudioDecode;
use crate::services::mods_host::fit;

/// The stage's folder in `modcache/`.
pub const CONTENT_DIR: &str = "content";
/// What to say of a stage's outputs at each start, one line each, beside their `plan.json` (none: no file).
const NOTES_FILE: &str = "notes.txt";
/// Script files a plan's key reads, at most.
const PLAN_FILES: usize = 512;
/// The bytes of a failed module's error on its mod's row, at most, and of its entry's before it (the log has them
/// whole): a Text of the Mods tab's page takes 4096 and a line's help 1024, with whom to tell and what the switch does
/// in them.
pub(super) const WHY_BYTES: usize = 400;
/// A script file's most bytes read for the key (`MODRT_MODULE_MAX`).
const SCRIPT_MAX: usize = 8 << 20;
/// A file of the mod's the outputs copy (a model, a texture, an animation), at most.
const ASSET_MAX: usize = 64 << 20;
/// A `bwav:` sound's samples, decoded, at most (128 MiB: about 11 minutes of 48 kHz stereo).
const SOUND_MAX: usize = 128 << 20;
/// A kept plan's most bytes.
const PLAN_MAX: usize = 16 << 20;
/// How deep the mod's folder is walked for the key.
const WALK_DEPTH: usize = 8;
/// The pause menu's table (an item's slot).
const POUCH_TABLE: &str = "UI/Pouch/PouchTable/PouchTable.game__ui__PouchTable.bgyml";

/// A script module's name (what the plan's key reads by content): JavaScript, or the TypeScript the game compiles; and
/// the manifest (`mod.toml`).
fn script_name(name: &str) -> bool {
    name.ends_with(".js")
        || name.ends_with(".mjs")
        || (name.ends_with(".ts") && !name.ends_with(".d.ts"))
        || name.ends_with(".tsx")
        || (name.ends_with(".mts") && !name.ends_with(".d.mts"))
        || crate::manifest::file::is_name(name)
}

/// What the outputs read of the player's game: its text archives, tables, flag list, pause-menu table and sound
/// links and lists.
#[derive(Debug, Default)]
struct Facts {
    mals: Vec<String>,
    tables: [Option<String>; 3],
    flags: Option<String>,
    pouch: Option<String>,
    sound_links: Option<String>,
    sound_lists: Option<String>,
}

/// The last file by name of a folder of the game's whose name starts with `prefix` and ends with `suffix`.
fn last_of(rom: &dyn Rom, dir: &str, prefix: &str, suffix: &str) -> Option<String> {
    rom.game_list(dir)?
        .into_iter()
        .filter(|(n, is_dir)| !is_dir && n.starts_with(prefix) && n.ends_with(suffix) && n.len() < 100)
        .map(|(n, _)| n)
        .max()
        .map(|n| format!("{dir}/{n}"))
}

fn facts(rom: &dyn Rom) -> Facts {
    let mut mals: Vec<String> = rom
        .game_list("Mals")
        .unwrap_or_default()
        .into_iter()
        .filter(|(n, is_dir)| !is_dir && n.ends_with(".sarc.zs") && n.len() < 80)
        .map(|(n, _)| format!("Mals/{n}"))
        .collect();
    mals.sort();
    mals.truncate(32);
    let prefix = ["ActorInfo.Product.", "GameActorInfo.Product.", "PouchActorInfo.Product."];
    Facts {
        mals,
        tables: prefix.map(|p| last_of(rom, "RSDB", p, ".rstbl.byml.zs")),
        flags: last_of(rom, "GameData", "GameDataList.Product.", ".byml.zs"),
        pouch: [POUCH_TABLE.to_owned(), format!("{POUCH_TABLE}.zs")].into_iter().find(|p| rom.game_size(p).is_some()),
        sound_links: last_of(rom, "SLink2", "slink2.Product.", ".bslnk.zs"),
        sound_lists: last_of(rom, "Sound/ResourceListPack", "BarslistPack.Product.", ".byml.zs"),
    }
}

/// The player's game as the outputs read it.
struct GameRom<'a>(&'a dyn Rom);

impl GameRom<'_> {
    fn model_file(&self, project: &str, fmdb: &str) -> bool {
        ["zs", "mc"].iter().any(|e| self.0.game_size(&format!("Model/{project}.{fmdb}.bfres.{e}")).is_some())
    }
}

impl GameFiles for GameRom<'_> {
    fn model_of(&self, name: &str) -> Result<GameModel, String> {
        if !name.contains('.')
            && let Some(pack) = self.0.game(&format!("Pack/Actor/{name}.pack.zs"))
        {
            // (an actor's: its ModelInfo, through its ActorParam's $parent chain)
            let (doc, _) = content::pack::component(&pack, name, "ModelInfo")
                .map_err(|e| format!("the game's {name} has no model ({e})"))?;
            let get = |k: &str| {
                doc.root.as_ref().and_then(|r| r.get(k)).and_then(content::byml::Node::text).filter(|s| !s.is_empty())
            };
            let (Some(project), Some(fmdb)) = (get("ModelProjectName"), get("FmdbName")) else {
                return Err(format!("the game's {name} has no model (its ModelInfo names none)"));
            };
            if !self.model_file(project, fmdb) {
                return Err(format!(
                    "the game's {name} names the model {project}.{fmdb}, which is no file of the game's"
                ));
            }
            return Ok(GameModel { project: project.to_owned(), fmdb: fmdb.to_owned() });
        }
        let (project, fmdb) = name.split_once('.').unwrap_or((name, name));
        if self.model_file(project, fmdb) {
            return Ok(GameModel { project: project.to_owned(), fmdb: fmdb.to_owned() });
        }
        Err(format!("the game has no actor {name} and no model Model/{project}.{fmdb}.bfres.zs"))
    }

    fn file(&self, path: &str) -> Option<Vec<u8>> {
        self.0.game(path)
    }

    fn schedule_of(&self, actor: &str) -> Result<GameSchedule, String> {
        let Some(pack) = self.0.game(&format!("Pack/Actor/{actor}.pack.zs")) else {
            return Err(format!("the game has no actor {actor}"));
        };
        let Some(file) = content::pack::reference(&pack, actor, "AISchedule") else {
            return Err(format!("the game's {actor} has no schedule (no AISchedule component)"));
        };
        // (its pack's member, or a file of the RomFS: the game keeps its NPCs' schedules there)
        let bytes = content::pack::member_bytes(&pack, &file).map(<[u8]>::to_vec).or_else(|| self.0.game(&file));
        let Some(bytes) = bytes else {
            return Err(format!("the game's {actor} names the schedule {file}, which is no file of the game's"));
        };
        let doc = content::byml::Document::read(&bytes)
            .map_err(|e| format!("the game's schedule {file} cannot be read ({e})"))?;
        Ok(GameSchedule::read(file, doc.root.as_ref()))
    }

    fn has(&self, path: &str) -> bool {
        self.0.game_size(path).is_some()
    }

    fn sound_set(&self, actor: &str) -> Result<String, String> {
        let Some(pack) = self.0.game(&format!("Pack/Actor/{actor}.pack.zs")) else {
            return Err(format!("the game has no actor {actor}"));
        };
        let none = || format!("the game's {actor} has no sound set (its SLink names none)");
        let (doc, _) = content::pack::component(&pack, actor, "SLink").map_err(|e| match e {
            content::pack::PackError::NoSuchComponent { .. } | content::pack::PackError::TakenAway { .. } => none(),
            e => format!("the game's {actor}: its SLink is not read: {e}"),
        })?;
        let user = doc.root.as_ref().and_then(|r| r.get("UserName")).and_then(content::byml::Node::text);
        user.filter(|s| !s.is_empty()).map(str::to_owned).ok_or_else(none)
    }

    fn animations_of(&self, actor: &str) -> Result<Vec<String>, String> {
        Ok(self.animation_entries(actor)?.into_iter().map(|(project, _)| project).collect())
    }

    fn retargets(&self, actor: &str) -> Vec<(String, String)> {
        let entries = self.animation_entries(actor).unwrap_or_default();
        entries.into_iter().filter_map(|(project, retarget)| Some((project, retarget?))).collect()
    }

    fn plays(&self, animations: &[String], clips: &[&str]) -> bool {
        animations.iter().any(|project| {
            self.0.game(&content::plan::animation_path(project)).is_some_and(|b| content::assets::anim_named(&b, clips))
        })
    }
}

impl GameRom<'_> {
    /// A game actor's animation files, in its Animation component's order: each one's name, and a retargeted one's
    /// `RetargetModel` ("" when its entry names none).
    fn animation_entries(&self, actor: &str) -> Result<Vec<(String, Option<String>)>, String> {
        use content::byml::Node;
        let Some(pack) = self.0.game(&format!("Pack/Actor/{actor}.pack.zs")) else {
            return Err(format!("the game has no actor {actor}"));
        };
        // (an actor with no Animation component has no clips at all, and no list to add one to)
        let Ok((doc, _)) = content::pack::component(&pack, actor, "Animation") else {
            return Err(format!("the game's {actor} has no Animation component: it plays no animation files"));
        };
        let list = doc.root.as_ref().and_then(|r| r.get("AnimationResources")).and_then(Node::as_array);
        Ok(list
            .into_iter()
            .flatten()
            .filter_map(|r| {
                let project = r.get("ModelProjectName").and_then(Node::text).filter(|p| !p.is_empty())?;
                let retarget = matches!(r.get("IsRetarget"), Some(Node::Bool(true)))
                    .then(|| r.get("RetargetModel").and_then(Node::text).unwrap_or_default().to_owned());
                Some((project.to_owned(), retarget))
            })
            .collect())
    }
}

/// The file of the mod's a recipe or a copy names (`zs:<file>`, `bntx:<format>:<file>`, `bwav:<loop>:<file>`, or
/// the path itself).
fn recipe_file(from: &str) -> &str {
    if let Some(f) = from.strip_prefix("zs:") {
        return f;
    }
    for r in ["bntx:", "bwav:"] {
        if let Some(rest) = from.strip_prefix(r) {
            return rest.split_once(':').map_or("", |(_, f)| f);
        }
    }
    from
}

/// The `from` of an alias's output: the game's RomFS path after it, read from the player's own game.
const GAME_COPY: &str = "game:";

/// The first line of a kept plan: the Longshot and the game build that made it. (The schema's hash is for a developer's
/// builds: the version's fingerprint leaves `game/` out.) A Longshot from before the stamps reads no JSON in it, and
/// runs the module.
fn plan_stamp() -> String {
    let h = mix_str(mix_str(SEED, &host_sys::info::version()), &host_sys::info::build_id());
    format!("{:016x}\n", mix_str(h, crate::bindings::SCHEMA_SHA256))
}

/// A path the outputs name, kept inside the stage's folder.
fn out_ok(rel: &str) -> bool {
    !rel.is_empty() && !rel.contains(['\\', ':']) && rel.split('/').all(|p| !p.is_empty() && p != "." && p != "..")
}

impl Loader {
    /// Whether a loading mod has a content module: the stage has something to run.
    #[must_use]
    pub fn has_content_modules(&self) -> bool {
        self.rows
            .iter()
            .any(|r| r.is_manifest() && self.loads(&r.id) && self.manifest(&r.id).is_some_and(|m| m.content.is_some()))
    }

    /// The content stage (see the module's doc): each loading mod's content module run (or its plan taken from the
    /// cache) in the list's order, its outputs made in `modcache/content/`, for [`Loader::publish_layers`] to serve
    /// and [`Loader::start`] to give the runtime's services. `services` are the stage's (a test's may be the
    /// runtime's); `rom` reads the player's game. After [`Loader::scan`] (run first when it has not). How many mods'
    /// content was added.
    pub fn content_stage(
        &mut self,
        services: &mut Services,
        runner: &mut dyn ContentRunner,
        rom: Arc<dyn Rom>,
    ) -> usize {
        self.scan();
        let mut added = 0;
        // (one pass: each module's view reads the patch folders the views above it read from the pass)
        self.view_pass = Some(Arc::default());
        for i in 0..self.rows.len() {
            let r = &self.rows[i];
            if !r.is_manifest()
                || r.chosen.is_none()
                || !self.loads(&r.id)
                || matches!(r.kind, RowKind::NativeSystem(_))
            {
                continue;
            }
            let Some(m) = self.manifest(&r.id) else { continue };
            let Some(module) = m.content.clone() else { continue };
            if self.stage_one(services, runner, &rom, i, &m, &module) {
                added += 1;
            }
        }
        self.view_pass = None;
        added
    }

    /// The content stage of the loading mod `id` alone (hot reload's, when its folder changed while the game runs:
    /// [`Loader::hot_layers`]): its plan taken from the cache when its scripts are the same, else its module run again,
    /// and its outputs found made or made now. `services` and `runner` are the stage's own, as at the start. Whether
    /// its content was added (its row's outputs kept for the layers' rebuild).
    pub fn content_stage_one(
        &mut self,
        services: &mut Services,
        runner: &mut dyn ContentRunner,
        rom: Arc<dyn Rom>,
        id: &str,
    ) -> bool {
        let Some(i) = self.row(id) else { return false };
        let r = &self.rows[i];
        if !r.is_manifest() || r.chosen.is_none() || !self.loads(id) || matches!(r.kind, RowKind::NativeSystem(_)) {
            return false;
        }
        let Some(m) = self.manifest(id) else { return false };
        let Some(module) = m.content.clone() else { return false };
        self.stage_one(services, runner, &rom, i, &m, &module)
    }

    /// What a content module may use: its mod's [`super::start_grants`].
    fn stage_grants(&self, services: &Services, i: usize, m: &ModManifest) -> Result<Grants, String> {
        let perms = services.perms.borrow();
        // (a mod of low-risk permissions with no way off the PC is never asked: what it requires is its own here, and
        // the start's grant keeps it in profile.json, crate::perms::Perms::grant_quiet; but one the player took back,
        // which it waits for as for any)
        let mut have = perms.granted_for(m);
        for p in m.permissions.iter().filter(|p| perms.gives_unasked(m, p)) {
            have.insert(p.clone());
        }
        super::start_grants(m, self.rows[i].system, &have).map_err(|e| e.to_string())
    }

    /// The folder a loading mod's content module runs in (a package unpacked into the cache first).
    fn stage_root(&mut self, i: usize) -> Result<PathBuf, String> {
        let c = self.rows[i].chosen.ok_or("not chosen")?;
        if !self.found[c].package {
            return Ok(self.found[c].path.clone());
        }
        if let Some(root) = self.rows[i].root.clone() {
            return Ok(root);
        }
        let root = self.unpack(c)?;
        self.rows[i].root = Some(root.clone());
        Ok(root)
    }

    /// The plan's key: the mod's script files and mod.toml by content, its other files by path, size and last write,
    /// and by value its settings marked `restart` and the other mods' settings its `reads` lists.
    fn plan_key(&self, services: &Services, id: &ModId, root: &Path, m: &ModManifest, grants: &[bool]) -> u64 {
        let mut h = mix_str(SEED, "longshot content plan 1");
        // (the grants the module's run depends on: a plan made with one is not kept once it is taken back, nor one made
        // without it once it is granted: an optional `content.read` gives a module its reads, a fallback without them)
        h = mix(h, &grants.iter().map(|g| u8::from(*g)).collect::<Vec<u8>>());
        h = mix_str(mix_str(h, crate::bindings::API_VERSION), "content 1");
        for s in m.settings.iter().filter(|s| s.restart) {
            h = mix_str(h, &s.id);
            let v = services.settings.borrow().value(&services.storage.borrow(), id.as_str(), m, &s.id);
            h = mix_str(h, v.as_deref().unwrap_or("(none)"));
        }
        // (and the other mods' settings it may read: `reads`)
        for read in &m.reads {
            h = mix_str(h, read);
            let v = read.split_once(':').and_then(|(other, key)| {
                let om = services.manifest(other);
                services.settings.borrow().other_value(&services.storage.borrow(), other, om.as_deref(), key)
            });
            h = mix_str(h, v.as_deref().unwrap_or("(none)"));
        }
        let (mut names, mut others) = (Vec::new(), 0u64);
        self.key_walk(root, "", 0, &mut names, &mut others);
        h = mix(h, &others.to_le_bytes());
        names.sort();
        for n in names {
            h = mix_str(h, &n);
            h = match self.cfg.disk.read_inside(root, &n, SCRIPT_MAX) {
                Ok(b) => mix(h, &b),
                Err(_) => mix_str(h, "(unreadable)"),
            };
        }
        h
    }

    fn key_walk(&self, root: &Path, rel: &str, depth: usize, names: &mut Vec<String>, others: &mut u64) {
        if depth >= WALK_DEPTH {
            return;
        }
        let dir = if rel.is_empty() { root.to_path_buf() } else { root.join(rel) };
        let Some(mut entries) = self.cfg.disk.list(&dir) else { return };
        entries.sort_by(|a, b| a.name.cmp(&b.name));
        for e in entries {
            let Some(name) = e.name else { continue };
            if name.starts_with('.')
                || names.len() >= PLAN_FILES
                || (depth == 0 && matches!(name.as_str(), "node_modules" | "romfs" | "patches"))
            {
                continue;
            }
            let sub = if rel.is_empty() { name.clone() } else { format!("{rel}/{name}") };
            match e.kind {
                EntryKind::Dir => self.key_walk(root, &sub, depth + 1, names, others),
                EntryKind::File if script_name(&sub) => names.push(sub),
                EntryKind::File => {
                    let (size, at) = self.cfg.disk.meta(&root.join(&sub)).unwrap_or((0, 0));
                    *others =
                        others.wrapping_add(mix(mix(mix_str(SEED, &sub), &size.to_le_bytes()), &at.to_le_bytes()));
                }
                EntryKind::Other => {}
            }
        }
    }

    /// One mod's stage: `true` with its outputs' folder kept in its row and its declarations for the runtime.
    fn stage_one(
        &mut self,
        services: &mut Services,
        runner: &mut dyn ContentRunner,
        rom: &Arc<dyn Rom>,
        i: usize,
        m: &Arc<ModManifest>,
        module: &str,
    ) -> bool {
        let t0 = host_sys::time::now_ns();
        let id = ModId::new(self.rows[i].id.as_str());
        let system = self.rows[i].system;
        self.rows[i].content_note.clear();
        self.list_grants(services, i, system);
        let grants = match self.stage_grants(services, i, m) {
            Ok(g) => g,
            Err(why) => {
                warn(&format!("mods: {id}: its content module is not run: {why}"));
                return false;
            }
        };
        let root = match self.stage_root(i) {
            Ok(r) => r,
            Err(why) => {
                warn(&format!("mods: {id}: its content module is not run: {why}"));
                return false;
            }
        };
        services.set_manifest(&id, Some(Arc::clone(m)));
        // (the mods its `reads` names that load in this run: their settings are read by their manifests, whether or not
        // they have a content module of their own; a mod that does not load reads as null, as it does in play)
        for other in m.reads.iter().filter_map(|r| r.split_once(':')).map(|(other, _)| other) {
            if services.manifest(other).is_none()
                && self.loads(other)
                && let Some(om) = self.manifest(other)
            {
                services.set_manifest(&ModId::new(other), Some(om));
            }
        }
        services.set_mod_root(&id, Some(root.clone()));
        // (granted, and the run plays in the mod's own profile that is not vanilla-compatible: the player's saves never
        // get a mod's flags)
        let allow_saved = grants.holds(Permission::SaveFlags) && services.plays_in_flags_profile(id.as_str());
        let lang = m.default_language.as_deref().unwrap_or("").to_owned();
        let base = self.cfg.cache_dir.join(CONTENT_DIR);
        let plan_path = base.join("plans").join(format!(
            "{:016x}.json",
            self.plan_key(
                services,
                &id,
                &root,
                m,
                &[
                    grants.holds(Permission::ContentAdd),
                    grants.holds(Permission::ContentPatch),
                    grants.holds(Permission::ContentRead),
                    allow_saved
                ]
            )
        ));
        // (what its sync reads read: the game with the layers of the rows above it, made at the first need)
        let mut view: Option<Rc<StageView>> = None;
        let mut view_of = |l: &mut Loader| -> Rc<StageView> {
            Rc::clone(view.get_or_insert_with(|| {
                let sources: Vec<_> = (0..i).filter_map(|j| l.layer_source(j)).collect();
                let pass = l.view_pass.clone().unwrap_or_default();
                Rc::new(StageView::in_pass(Arc::clone(rom), Arc::clone(&l.cfg.disk), &sources, pass))
            }))
        };
        // (the declarations: the plan this Longshot made before of the same files, else the content module run now)
        let stamp = plan_stamp();
        let kept = match self.cfg.disk.read(&plan_path, PLAN_MAX) {
            Ok(text) if !text.starts_with(stamp.as_bytes()) => {
                log(&format!(
                    "mods: {id}: content: another Longshot or game build made the kept plan: its module runs again"
                ));
                None
            }
            Ok(text) => match Content::from_plan(id.as_str(), &lang, &text[stamp.len()..]) {
                Ok(c) if !allow_saved && c.saved_flags() > 0 => {
                    log(&format!(
                        "mods: {id}: content: the kept plan declares saved flags, and save.flags is not granted: its module runs again"
                    ));
                    None
                }
                Ok(c) if !c.reads().is_empty() => match view_of(self).changed(c.reads()) {
                    Some(target) => {
                        log(&format!(
                            "mods: {id}: content: {target}, which its module read, reads otherwise now: its module runs again"
                        ));
                        None
                    }
                    None => Some(c),
                },
                Ok(c) => Some(c),
                Err(e) => {
                    log(&format!("mods: {id}: content: the kept plan is not used ({e}): its module runs again"));
                    None
                }
            },
            Err(_) => None,
        };
        let ran = kept.is_none();
        let c = if let Some(c) = kept {
            services.content_added(&id, c.clone());
            c
        } else {
            services.perms.get_mut().started(id.as_str(), grants);
            services.content_begin(&id, &lang, allow_saved);
            let view = view_of(self);
            services.content_reads(Some(Rc::clone(&view) as Rc<dyn crate::services::host::StageReader>));
            let run = runner.run(services, &ContentModule { id: &id, root: &root, module, system });
            services.perms.get_mut().gone(id.as_str());
            if let Err(why) = run {
                services.content_abort();
                warn(&format!(
                    "mods: {id}: its content module ({module}) failed: {why}: nothing of its content is added"
                ));
                self.rows[i].content_note = format!(
                    "Its content was not added: its content module failed ({}). Please tell the mod's author.",
                    fit(&why, WHY_BYTES)
                );
                return false;
            }
            let Some(mut c) = services.content_end() else { return false };
            let reads = view.take_reads();
            let n = reads.len();
            if !c.set_reads(reads) {
                // (a plan whose reads are not all kept could be taken when one changed: none is kept)
                warn(&format!(
                    "mods: {id}: content: its module read {n} files, more than a plan keeps ({}): it runs again at every start",
                    content::plan::READS
                ));
            } else if !(self.cfg.disk.make_dirs(&base.join("plans"))
                && self.cfg.disk.write_atomic(&plan_path, (stamp + &c.plan()).as_bytes()))
            {
                warn(&format!(
                    "mods: {id}: content: its plan cannot be kept ({}): its module runs again at the next start",
                    plan_path.display()
                ));
            }
            c
        };
        // (a tree that adds nodes: the game's tree schema, which the new packs' trees are checked by, made once a run)
        if c.adds_nodes() && !self.schema_checked {
            self.schema_checked = true;
            content::merge::ainb_schema(rom.as_ref(), &self.cfg.cache_dir);
        }
        let decoder = services.hosts().decode.clone();
        let Some((dir, made)) = self.stage_outputs(&id, &root, &c, rom.as_ref(), decoder.as_deref()) else {
            services.content_forget(&id);
            self.rows[i].content_note = "Its content was not added: it could not be made (the log says why).".into();
            return false;
        };
        let mut counts = std::collections::BTreeMap::<&str, usize>::new();
        for e in c.entries() {
            *counts.entry(e.kind.name()).or_default() += 1;
        }
        let said: Vec<String> = counts.iter().map(|(k, n)| format!("{n} {k}")).collect();
        log(&format!(
            "mods: {id}: content: {} ({}, {}), {} ms",
            if said.is_empty() { "nothing declared".to_owned() } else { said.join(", ") },
            if ran { "its module run" } else { "the plan kept" },
            match made {
                Some(0) => "nothing to make",
                Some(_) => "made now",
                None => "made before",
            },
            (host_sys::time::now_ns() - t0) / 1_000_000
        ));
        self.rows[i].content_out = Some(dir);
        self.content_kept.retain(|(k, _)| k != &id);
        self.content_kept.push((id, c));
        true
    }

    /// A stage's outputs made in `modcache/content/<key>/` (found made before, or written now, `plan.json` last): the
    /// folder, and how many files were written now (`None`: made before). `None` when they cannot be made.
    fn stage_outputs(
        &self,
        id: &ModId,
        root: &Path,
        c: &Content,
        rom: &dyn Rom,
        decoder: Option<&dyn AudioDecode>,
    ) -> Option<(PathBuf, Option<usize>)> {
        if c.has_independent_item_slots() && !game_core::equipment::independent_slots_available() {
            warn(&format!("mods: {id}: this game build does not support independent item slots"));
            return None;
        }
        let disk = self.cfg.disk.as_ref();
        let f = facts(rom);
        let mals: Vec<&str> = f.mals.iter().map(String::as_str).collect();
        let game_rom = GameRom(rom);
        let game = Game {
            mals: &mals,
            actor_info: f.tables[0].as_deref(),
            game_actor_info: f.tables[1].as_deref(),
            pouch_actor_info: f.tables[2].as_deref(),
            game_data_list: f.flags.as_deref(),
            pouch_table: f.pouch.as_deref(),
            sound_links: f.sound_links.as_deref(),
            sound_lists: f.sound_lists.as_deref(),
            files: Some(&game_rom),
        };
        if c.entries().any(|e| e.kind == content::plan::Kind::Flag) && f.flags.is_none() {
            warn(&format!("mods: {id}: content: the game has no GameData/GameDataList file: its flags are not added"));
        }
        let outputs = match c.outputs(&game) {
            Ok(o) => o,
            Err(e) => {
                warn(&format!("mods: {id}: its content cannot be made: {e}"));
                return None;
            }
        };
        // (the key: the plan's outputs, the mod's files they copy by size and last write)
        let mut key = mix(mix_str(SEED, "longshot content outputs"), &content::plan::VERSION.to_le_bytes());
        for o in &outputs {
            key = mix_str(key, &o.path);
            match &o.file {
                OutputFile::Bytes(b) => key = mix(key, b),
                OutputFile::Copy { from } => {
                    key = mix_str(key, from);
                    if let Some(game) = from.strip_prefix(GAME_COPY) {
                        // (an alias's game file by its bytes: a game update that changes it makes the copy again, and
                        // a file the game lacks, or cannot be read, is not one that is empty)
                        key = match rom.game(game) {
                            Some(d) => mix(mix_str(key, "game file"), &d),
                            None if rom.game_size(game).is_some() => mix_str(key, "game file unreadable"),
                            None => mix_str(key, "no game file"),
                        };
                        continue;
                    }
                    let (size, at) = disk.meta(&root.join(recipe_file(from))).unwrap_or((0, 0));
                    key = mix(mix(key, &size.to_le_bytes()), &at.to_le_bytes());
                }
            }
        }
        let dir = self.cfg.cache_dir.join(CONTENT_DIR).join(format!("{key:016x}"));
        // (what to say of it: written as it is made, and said again at each start. A folder made before the notes were
        // has another key: `content::plan::VERSION` is in it, so no plan.json is found with notes never made)
        let notes_path = dir.join(NOTES_FILE);
        let say = |line: &str| warn(&format!("mods: {id}: content: {line}"));
        if disk.kind(&dir.join("plan.json")) == Some(EntryKind::File) {
            let notes = disk.read(&notes_path, PLAN_MAX).unwrap_or_default();
            String::from_utf8_lossy(&notes).lines().for_each(say);
            return Some((dir, None));
        }
        let notes = c.notes(&game);
        notes.iter().for_each(|line| say(line));
        if !notes.is_empty() && !(disk.make_dirs(&dir) && disk.write_atomic(&notes_path, notes.join("\n").as_bytes())) {
            warn(&format!("mods: {id}: content: {} cannot be written", notes_path.display()));
        }
        let mut written = 0;
        // (an alias, a mesh or a skin's image not made: its folder is left without its plan, made again at the next
        // start, as a full disk or a locked file may have stopped it; the plan's key is the files' size and last write,
        // which a file unlocked does not change)
        let mut again = false;
        for o in &outputs {
            if !out_ok(&o.path) {
                continue;
            }
            if again && o.path == "plan.json" {
                warn(&format!(
                    "mods: {id}: content: an alias, a mesh or a skin's image was not made: its outputs are made again \
                     at the next start"
                ));
                continue;
            }
            let path = dir.join(&o.path);
            let made = match &o.file {
                OutputFile::Bytes(b) => path.parent().is_some_and(|p| disk.make_dirs(p)) && disk.write_atomic(&path, b),
                OutputFile::Copy { from } => match self.make_copy(root, &o.path, from, &path, rom, decoder) {
                    Ok(()) => true,
                    Err(why) => {
                        // (the rest is still made: a missing model leaves the actor with its own)
                        warn(&format!("mods: {id}: content: {} is not made: {why}", o.path));
                        again |= from.starts_with(GAME_COPY)
                            || o.path.starts_with("meshes/")
                            || o.path.starts_with("skins/");
                        continue;
                    }
                },
            };
            if !made {
                warn(&format!("mods: {id}: its content cannot be made: {} cannot be written", path.display()));
                return None;
            }
            written += 1;
        }
        Some((dir, Some(written)))
    }

    /// One copied or made output: one of the player's own game files (`game:<RomFS path>`, an alias), a file of the
    /// mod's as it is (`<file>`), as a zstd frame (`zs:<file>`), a PNG or KTX2
    /// made a BNTX texture (`bntx:<bc7|rgba8>-<srgb|unorm>:<file>`), or a WAV or Ogg Vorbis sound made the game's
    /// stream at `rel` (`bwav:<game|none|sample>:<file>`: its channels, and its loop as asked).
    fn make_copy(
        &self,
        root: &Path,
        rel: &str,
        from: &str,
        path: &Path,
        rom: &dyn Rom,
        decoder: Option<&dyn AudioDecode>,
    ) -> Result<(), String> {
        let disk = self.cfg.disk.as_ref();
        let read =
            |file: &str| disk.read_inside(root, file, ASSET_MAX).map_err(|e| format!("{file} cannot be read: {e}"));
        if !path.parent().is_some_and(|p| disk.make_dirs(p)) {
            return Err(format!("{} cannot be made", path.display()));
        }
        if let Some(game) = from.strip_prefix(GAME_COPY) {
            // (an alias: the player's own game file, decoded and written again as it was, a zstd frame for a .zs)
            let data = rom.game(game).ok_or_else(|| match rom.game_size(game) {
                Some(n) => format!("the game's {game} ({n} bytes) cannot be read or decoded"),
                None => format!("the game has no {game} to serve at {rel}"),
            })?;
            return if rom.write(path, &data, content::plan::is_zs(game)) {
                Ok(())
            } else {
                Err("it cannot be written".into())
            };
        }
        if let Some(file) = from.strip_prefix("zs:") {
            let data = read(file)?;
            return if rom.write(path, &data, true) { Ok(()) } else { Err("it cannot be written".into()) };
        }
        match content::assets::recipe::Recipe::parse(from) {
            Some(content::assets::recipe::Recipe::Bntx { bc7, srgb, file }) => {
                let bntx = content::assets::recipe::make_bntx(rel, bc7, srgb, file, &read(file)?)?;
                return if rom.write(path, &bntx, true) { Ok(()) } else { Err("it cannot be written".into()) };
            }
            Some(content::assets::recipe::Recipe::Bwav { how, file }) => {
                // (the game's stream it replaces says the channels and whether it loops)
                let game = rel.strip_prefix("romfs/").unwrap_or(rel);
                let head = rom.game(game).ok_or_else(|| format!("the game has no {game} for {file} to replace"))?;
                let stream = content::assets::bwav::stream(game, &head)?;
                let pcm = crate::services::audio_mix::decode_whole(&read(file)?, SOUND_MAX, decoder)
                    .map_err(|e| format!("{file}: {e}"))?;
                let bwav =
                    content::assets::bwav::from_sound(&pcm.samples, usize::from(pcm.channels), pcm.rate, stream, how)
                        .map_err(|e| format!("{file}: {e}"))?;
                return if rom.write(path, &bwav, false) { Ok(()) } else { Err("it cannot be written".into()) };
            }
            _ => {}
        }
        let data = read(from)?;
        if disk.write_atomic(path, &data) { Ok(()) } else { Err("it cannot be written".into()) }
    }
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;
    use std::path::Path;

    use content::byml::{Dict, Document, Node};
    use content::patch::flag_hash;
    use content::plan::{Content, Game, GameFiles, GameModel, GameSchedule, OutputFile};

    use super::GameRom;

    #[test]
    fn the_stages_key_stays_fnv_1a() {
        assert_eq!(super::mix_str(super::mix(super::SEED, b"longshot"), "stage"), 0xe4ad_6f78_de0f_c9cd);
    }

    /// The game's files in memory.
    struct Files(BTreeMap<String, Vec<u8>>);

    impl content::merge::Rom for Files {
        fn game(&self, rel: &str) -> Option<Vec<u8>> {
            self.0.get(rel).cloned()
        }
        fn game_list(&self, _rel: &str) -> Option<Vec<(String, bool)>> {
            None
        }
        fn game_size(&self, rel: &str) -> Option<u64> {
            self.0.get(rel).map(|d| d.len() as u64)
        }
        fn host(&self, _path: &Path, _zs: bool) -> Option<Vec<u8>> {
            None
        }
        fn exists(&self, _path: &Path) -> bool {
            false
        }
        fn write(&self, _path: &Path, _data: &[u8], _zs: bool) -> bool {
            false
        }
    }

    const SOLDIER: &str = "Npc_Hylia_Soldier_Test";
    const SCHEDULE: &str = "Component/AIScheduleParam/Npc_Hylia_Soldier_Test.game__component__AIScheduleParam.bgyml";
    /// The equipment states as the game's schedules name them (mmh3 of "Hold"; of another state, a stand-in).
    const HOLD: u32 = 1_627_154_745;
    const PUT_AWAY: u32 = 7;
    /// A talk turn type, a sleeping posture: stand-ins for the game's U32 hashes, not its values.
    const TURN: u32 = 3_000_000_011;
    const ASLEEP: u32 = 9;

    fn dict(fields: Vec<(&str, Node)>) -> Node {
        let mut d = Dict::new();
        for (k, v) in fields {
            d.insert(k.as_bytes(), v);
        }
        Node::Dict(d)
    }

    fn byml(root: Node) -> Vec<u8> {
        Document { big_endian: false, version: 7, root: Some(root) }.write().unwrap()
    }

    fn action(kind: &str, setting: Vec<(&str, Node)>) -> Node {
        dict(vec![
            ("ActionTimeDivision", Node::UInt(flag_hash(b"Free"))),
            ("ActionType", Node::UInt(flag_hash(kind.as_bytes()))),
            ("Setting", dict(setting)),
            ("StartTime", Node::UInt(6)),
        ])
    }

    /// A soldier's schedule as the game's are made: the default's day starts asleep in bed, then a run along his
    /// rail (holding his spear), then a seat at a place; the story's one schedule is a night asleep, the spear held
    /// too.
    fn soldier_schedule() -> Document {
        let asleep = |equipment: u32| {
            action(
                "Sleep",
                vec![
                    ("CanAwake", Node::Bool(false)),
                    ("EquipmentStateWhenWalk", Node::UInt(equipment)),
                    ("IsSleepInBed", Node::Bool(true)),
                    ("PostureTypeWhenWait", Node::UInt(ASLEEP)),
                ],
            )
        };
        let walk = action(
            "Wander1",
            vec![
                ("EquipmentStateWhenWait", Node::UInt(HOLD)),
                ("EquipmentStateWhenWalk", Node::UInt(HOLD)),
                ("EventTurnTypeWhenWait", Node::UInt(TURN)),
                ("IsTurnToTargetFromVeryClose", Node::Bool(true)),
                ("IsTurnToTerror", Node::Bool(false)),
                ("MovingAS", Node::string("Run")),
                ("WaitBehaviorPostTalkTime", Node::Int(2)),
                ("WaitMovePostTalkTime", Node::Int(3)),
            ],
        );
        let seat = action(
            "Action1",
            vec![
                ("ArrivalAS", Node::string("Sit")),
                ("EquipmentStateWhenWalk", Node::UInt(HOLD)),
                ("IsAlignmentWaitPosition", Node::Bool(true)),
            ],
        );
        let story = dict(vec![
            ("ActionSchedule", Node::Array(vec![asleep(HOLD)])),
            ("ConditionFlag", Node::string("Story_IsNight")),
        ]);
        Document {
            big_endian: false,
            version: 7,
            root: Some(dict(vec![
                ("ConditionalSchedule", Node::Array(vec![story])),
                ("DefaultSchedule", dict(vec![("ActionSchedule", Node::Array(vec![asleep(PUT_AWAY), walk, seat]))])),
            ])),
        }
    }

    /// A game with the soldier: his pack (an ActorParam naming his schedule) and his schedule, a file of the RomFS.
    fn soldier_game() -> Files {
        let param =
            byml(dict(vec![("Components", dict(vec![("AIScheduleRef", Node::string(&format!("?{SCHEDULE}")))]))]));
        let pack =
            content::sarc::build(&[(&format!("Actor/{SOLDIER}.engine__actor__ActorParam.bgyml"), &param)]).unwrap();
        let mut files = BTreeMap::new();
        files.insert(format!("Pack/Actor/{SOLDIER}.pack.zs"), pack);
        files.insert(SCHEDULE.to_owned(), soldier_schedule().write().unwrap());
        Files(files)
    }

    /// The player's game as the stage reads it, its soldier's run taken as there (his animation files are not made
    /// here).
    struct Running<'a>(GameRom<'a>);

    impl GameFiles for Running<'_> {
        fn model_of(&self, name: &str) -> Result<GameModel, String> {
            self.0.model_of(name)
        }
        fn file(&self, path: &str) -> Option<Vec<u8>> {
            self.0.file(path)
        }
        fn schedule_of(&self, actor: &str) -> Result<GameSchedule, String> {
            self.0.schedule_of(actor)
        }
        fn animations_of(&self, _actor: &str) -> Result<Vec<String>, String> {
            Ok(Vec::new())
        }
        fn plays(&self, _animations: &[String], _clips: &[&str]) -> bool {
            true
        }
    }

    /// A mod's copy of the soldier placed in the field with a patrol along its path, `gait` its patrol's own; the
    /// copy's schedule as its pack's patch makes it from the game's.
    fn patrolled(gait: &str) -> Node {
        let mut c = Content::new("a/b", "");
        let rail = c
            .declare("path", br#"{"id": "Round", "map": "Field", "age": "adult", "points": [[0, 0, 0], [8, 0, 0]]}"#)
            .unwrap();
        let guard = c.declare("actor", format!(r#"{{"id": "Guard", "from": "{SOLDIER}"}}"#).as_bytes()).unwrap();
        let placed = c
            .declare(
                "place",
                format!(
                    r#"{{"id": "Post", "map": "Field", "age": "adult", "layer": "static", "actor": "{guard}",
                        "position": [2, 0, 0]}}"#
                )
                .as_bytes(),
            )
            .unwrap();
        let def = format!(r#"{{"path": "{rail}", "actor": "{guard}", "placement": "{placed}"{gait}}}"#);
        c.declare("patrol", def.as_bytes()).unwrap();
        let rom = soldier_game();
        let out = c.outputs(&Game { files: Some(&Running(GameRom(&rom))), ..Game::default() }).unwrap();
        let path = format!("packs/{guard}/AIScheduleRef.json");
        let Some(OutputFile::Bytes(patch)) = out.iter().find(|o| o.path == path).map(|o| &o.file) else {
            panic!("no {path}")
        };
        let patch = content::patch::Patch::parse(patch).unwrap();
        let mut schedule = soldier_schedule();
        let a = content::patch::apply(&mut schedule, &[content::patch::PatchUse { patch: &patch, layer: 1 }]);
        assert!(a.failures.is_empty(), "{:?}", a.failures);
        schedule.root.unwrap()
    }

    /// The Setting of the first action of the default schedule (`None`) or of the story's schedule of that index.
    fn setting(root: &Node, story: Option<usize>) -> Dict {
        let at = match story {
            None => root.get("DefaultSchedule").unwrap(),
            Some(n) => &root.get("ConditionalSchedule").unwrap().as_array().unwrap()[n],
        };
        let actions = at.get("ActionSchedule").unwrap().as_array().unwrap();
        assert_eq!(actions.len(), 1, "the patrol's one walk in place of the game's day");
        assert_eq!(actions[0].get("ActionType"), Some(&Node::UInt(flag_hash(b"Wander1"))));
        match actions[0].get("Setting") {
            Some(Node::Dict(d)) => d.clone(),
            other => panic!("a Setting dictionary: {other:?}"),
        }
    }

    /// A Setting's keys and values, for a failure's message.
    fn shown(d: &Dict) -> Vec<String> {
        d.iter().map(|(k, v)| format!("{}: {v:?}", String::from_utf8_lossy(k))).collect()
    }

    #[test]
    fn a_patrol_keeps_the_characters_own_settings_of_the_games_walk() {
        let root = patrolled("");
        let walk = setting(&root, None);
        // (the soldier's own: his spear held walking and waiting, how he turns to a talk, after a talk, at a fright;
        // each of the type the game's file has, a U32 kept a U32)
        assert_eq!(
            walk.get("EquipmentStateWhenWalk"),
            Some(&Node::UInt(HOLD)),
            "his spear held as he walks: {:?}",
            shown(&walk)
        );
        assert_eq!(walk.get("EquipmentStateWhenWait"), Some(&Node::UInt(HOLD)));
        assert_eq!(walk.get("EventTurnTypeWhenWait"), Some(&Node::UInt(TURN)));
        assert_eq!(walk.get("WaitBehaviorPostTalkTime"), Some(&Node::Int(2)));
        assert_eq!(walk.get("IsTurnToTerror"), Some(&Node::Bool(false)));
        // (the walk's defaults yield to the game's own values where it has them)
        assert_eq!(walk.get("IsTurnToTargetFromVeryClose"), Some(&Node::Bool(true)));
        assert_eq!(walk.get("WaitMovePostTalkTime"), Some(&Node::Int(3)));
        // (from the game's walk, not the day's first action, his sleep: nothing of a bed, and not put away)
        for key in ["CanAwake", "IsSleepInBed", "PostureTypeWhenWait"] {
            assert_eq!(walk.get(key), None, "{key} is the game's sleep's: {:?}", shown(&walk));
        }
        // (the game's walk runs, the patrol's walks: the gait is the patrol's alone)
        assert_eq!(walk.get("MovingAS"), None, "a walk is the game's own gait: {:?}", shown(&walk));
        // (a place's keys are the game's place's)
        assert_eq!(walk.get("ArrivalAS"), None);
        assert_eq!(walk.get("IsAlignmentWaitPosition"), None);
        // (the story's schedule has no walk of the game's: its first action, a sleep, with only the character's own)
        let night = setting(&root, Some(0));
        assert_eq!(night.get("EquipmentStateWhenWalk"), Some(&Node::UInt(HOLD)), "{:?}", shown(&night));
        for key in ["CanAwake", "IsSleepInBed", "PostureTypeWhenWait"] {
            assert_eq!(night.get(key), None, "{key} is the game's sleep's: {:?}", shown(&night));
        }
        // (and where the game's has none, the walk's own)
        assert_eq!(night.get("IsTurnToTargetFromVeryClose"), Some(&Node::Bool(false)));
        assert_eq!(night.get("WaitMovePostTalkTime"), Some(&Node::Int(0)));
    }

    #[test]
    fn a_patrols_run_is_its_own() {
        let root = patrolled(r#", "gait": "run""#);
        let walk = setting(&root, None);
        assert_eq!(walk.get("MovingAS"), Some(&Node::string("Run")));
        assert_eq!(walk.get("EquipmentStateWhenWalk"), Some(&Node::UInt(HOLD)), "{:?}", shown(&walk));
    }
}
