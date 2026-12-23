//! The generated traits of the services the first pass ported, wired as thin calls: `longshot/storage` (the `Store`
//! interface of each scope, `storage.save.slot`, `storage.save.flags`), `longshot/settings` and
//! `longshot/permissions`.

use std::sync::Arc;

use crate::bindings::{
    EventId, Permission, PermissionsApi, SaveFlagChange, SaveFlagsOfApi, SaveProfile, SaveSlot, SaveStart, SettingsApi,
    StorageSaveApi, StorageSaveFlagsApi, StorageSavesApi, StoreApi, StoreBinding, TitleSkip,
};
use crate::call::{CallCx, Context, ModId, Promise};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::manifest::ModManifest;
use crate::script::ScriptHost;
use crate::storage::{Scope, Storage, flags_joined};
use crate::value::Json;
use crate::value::{Handle, ToValue};
use game_sites::MainThread;
use serde_json::Value as J;

use super::Services;

fn scope_of(b: StoreBinding) -> Scope {
    match b {
        StoreBinding::StorageGlobal => Scope::Global,
        StoreBinding::StorageProfile => Scope::Profile,
        StoreBinding::StorageSave => Scope::Save,
    }
}

/// A stored value's JSON text as a value (`null` for none).
fn json_or_null(text: Option<Arc<str>>) -> ApiResult<Json> {
    match text {
        Some(t) => Json::parse(&t),
        None => Ok(Json::null()),
    }
}

impl Services {
    /// The calling mod's manifest: `ContextError` when it has none (a call from a mod the loader does not know).
    pub(crate) fn manifest_of(&self, cx: &CallCx<'_>) -> ApiResult<Arc<ModManifest>> {
        self.manifest(cx.mod_id.as_str()).ok_or_else(|| ApiError::context("the mod is not running"))
    }

    fn storage_mut(&self) -> std::cell::RefMut<'_, Storage> {
        self.storage.borrow_mut()
    }
}

impl StoreApi for Services {
    fn get(&self, cx: &mut CallCx<'_>, binding: StoreBinding, key: &str) -> ApiResult<Json> {
        let main = cx.main()?;
        let text = self.storage.borrow().get(main, cx.mod_id.as_str(), scope_of(binding), key)?;
        json_or_null(text)
    }

    fn has(&self, cx: &mut CallCx<'_>, binding: StoreBinding, key: &str) -> ApiResult<bool> {
        let main = cx.main()?;
        self.storage.borrow().has(main, cx.mod_id.as_str(), scope_of(binding), key)
    }

    fn set(&self, cx: &mut CallCx<'_>, binding: StoreBinding, key: &str, value: &Json) -> ApiResult<()> {
        let main = cx.main()?;
        self.storage_mut().set(main, cx.mod_id.as_str(), scope_of(binding), key, value.as_str())
    }

    fn remove(&self, cx: &mut CallCx<'_>, binding: StoreBinding, key: &str) -> ApiResult<()> {
        let main = cx.main()?;
        self.storage_mut().remove(main, cx.mod_id.as_str(), scope_of(binding), key)
    }

    fn keys(&self, cx: &mut CallCx<'_>, binding: StoreBinding) -> ApiResult<Vec<String>> {
        let main = cx.main()?;
        self.storage.borrow().keys(main, cx.mod_id.as_str(), scope_of(binding))
    }

    fn used_bytes(&self, cx: &mut CallCx<'_>, binding: StoreBinding) -> ApiResult<i64> {
        let main = cx.main()?;
        self.storage.borrow().used_bytes(main, cx.mod_id.as_str(), scope_of(binding))
    }

    fn data_version(&self, cx: &mut CallCx<'_>, binding: StoreBinding) -> ApiResult<i64> {
        let main = cx.main()?;
        self.storage.borrow().data_version(main, cx.mod_id.as_str(), scope_of(binding))
    }

    fn set_data_version(&self, cx: &mut CallCx<'_>, binding: StoreBinding, version: i64) -> ApiResult<()> {
        let main = cx.main()?;
        self.storage_mut().set_data_version(main, cx.mod_id.as_str(), scope_of(binding), version)
    }
}

impl StorageSaveApi for Services {
    fn slot(&self, cx: &mut CallCx<'_>) -> ApiResult<Option<i64>> {
        let main = cx.main()?;
        Ok(self.storage.borrow().slot(main).map(i64::from))
    }
}

impl StorageSaveFlagsApi for Services {
    fn get(&self, cx: &mut CallCx<'_>, name: &str) -> ApiResult<i64> {
        let main = cx.main()?;
        let m = self.manifest_of(cx)?;
        self.storage.borrow().flag_get(main, cx.mod_id.as_str(), &m, name)
    }

    fn has(&self, cx: &mut CallCx<'_>, name: &str) -> ApiResult<bool> {
        let m = self.manifest_of(cx)?;
        Ok(Storage::flag_has(&m, name))
    }

    fn set(&self, cx: &mut CallCx<'_>, name: &str, value: i64) -> ApiResult<()> {
        let main = cx.main()?;
        let m = self.manifest_of(cx)?;
        self.storage_mut().flag_set(main, cx.mod_id.as_str(), &m, name, value)
    }

    fn names(&self, cx: &mut CallCx<'_>) -> ApiResult<Vec<String>> {
        let m = self.manifest_of(cx)?;
        Ok(Storage::flag_names(&m))
    }

    fn of(&self, cx: &mut CallCx<'_>, id: &str) -> ApiResult<Handle> {
        let me = self.manifest_of(cx)?;
        let owner = self.flags_owner(id)?;
        if owner.id != me.id && !flags_joined(&owner, &me) {
            return Err(ApiError::new(
                ErrorClass::Permission,
                format!(
                    "{id}'s save flags are reached by the mods joined to it by a dependency (either way): {} is not",
                    me.id
                ),
            ));
        }
        let mut t = self.save_flags_of.borrow_mut();
        if let Some((h, _, _)) = t.iter().find(|(_, by, of)| **by == *cx.mod_id && of.as_str() == id) {
            return Ok(h);
        }
        t.insert(cx.mod_id, id.to_owned())
            .ok_or_else(|| ApiError::limit(format!("{FLAGS_OF} handles of save.flags.of are held, every mod's")))
    }
}

/// The handles of `storage.save.flags.of` held at once, all mods together (one a mod and owner: a mod asking again
/// gets the same).
pub(crate) const FLAGS_OF: usize = 4096;

impl SaveFlagsOfApi for Services {
    fn get(&self, cx: &mut CallCx<'_>, this: Handle, name: &str) -> ApiResult<i64> {
        let main = cx.main()?;
        let owner = self.flags_of_handle(cx, this, Some(name))?;
        self.storage.borrow().flag_get(main, &owner.id, &owner, name)
    }

    fn has(&self, cx: &mut CallCx<'_>, this: Handle, name: &str) -> ApiResult<bool> {
        let owner = self.flags_of_handle(cx, this, None)?;
        Ok(owner.save_flag(name).is_some_and(|f| f.shared || owner.id == *cx.mod_id.as_str()))
    }

    fn set(&self, cx: &mut CallCx<'_>, this: Handle, name: &str, value: i64) -> ApiResult<()> {
        let main = cx.main()?;
        let owner = self.flags_of_handle(cx, this, Some(name))?;
        self.storage_mut().flag_set(main, &owner.id, &owner, name, value)
    }

    fn names(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<Vec<String>> {
        let owner = self.flags_of_handle(cx, this, None)?;
        let own = owner.id == *cx.mod_id.as_str();
        Ok(owner.save_flags.iter().filter(|f| own || f.shared).map(|f| f.id.clone()).collect())
    }
}

impl Services {
    /// The mod whose save flags `of` reaches: loaded in this run ([`Services::loaded_in_run`]: running, or a mod with
    /// no code), else `NotAvailableError`.
    pub(crate) fn flags_owner(&self, id: &str) -> ApiResult<Arc<ModManifest>> {
        match self.manifest(id) {
            Some(m) if self.loaded_in_run(&ModId::new(id)) => Ok(m),
            _ => Err(ApiError::new(
                ErrorClass::NotAvailable,
                format!("{id} is not loaded in this run (off, or its code stopped): its save flags are not reached"),
            )),
        }
    }

    /// A `SaveFlagsOf` handle's mod (running), and with `name` that flag one the caller reaches: shared, or the
    /// caller's own (`UnknownNameError` otherwise, as a flag not declared).
    fn flags_of_handle(&self, cx: &CallCx<'_>, this: Handle, name: Option<&str>) -> ApiResult<Arc<ModManifest>> {
        let id =
            self.save_flags_of.borrow().get(cx.mod_id, this).cloned().ok_or_else(|| ApiError::stale("SaveFlagsOf"))?;
        let owner = self.flags_owner(&id)?;
        if let Some(n) = name
            && owner.id != *cx.mod_id.as_str()
            && !owner.save_flag(n).is_some_and(|f| f.shared)
        {
            let n: String = n.chars().take(80).collect();
            return Err(ApiError::new(
                ErrorClass::UnknownName,
                format!("no shared flag named \"{n}\" in {id}'s mod.toml \"saveFlags\""),
            ));
        }
        Ok(owner)
    }

    /// `storage.save.flagChanged` (order 48): each save flag set to another value since the last frame's, told to its
    /// mod and, a shared flag, to the running mods joined to it, in load order. A flag of a mod loaded with no code is
    /// told to the mods joined to it alone (its own mod has none to tell).
    pub(crate) fn save_flags_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        let changes = self.storage.get_mut().take_flag_changes(main);
        let ev = EventId::StorageSaveFlagChanged as u16;
        if changes.is_empty() || !scripts.listened(ev) {
            return;
        }
        let frame = self.frame_no();
        let order: Vec<(ModId, Arc<ModManifest>)> = {
            let manifests = self.manifests.borrow();
            let running = self.running.borrow();
            self.load_order
                .borrow()
                .iter()
                .filter(|id| running.contains_key(*id))
                .filter_map(|id| manifests.get(id).map(|m| (id.clone(), Arc::clone(m))))
                .collect()
        };
        for c in changes {
            let Some(owner) = self.manifest(&c.owner).filter(|_| self.loaded_in_run(&ModId::new(c.owner.as_str())))
            else {
                continue;
            };
            let owner = &owner;
            let shared = owner.save_flag(&c.name).is_some_and(|f| f.shared);
            let to: Vec<ModId> = order
                .iter()
                .filter(|(id, m)| id.as_str() == c.owner || (shared && flags_joined(owner, m)))
                .map(|(id, _)| id.clone())
                .collect();
            let p =
                SaveFlagChange { frame, r#mod: c.owner, name: c.name, value: c.value, previous: c.previous }.to_value();
            for id in &to {
                scripts.fire(main, self, ev, &p, Some(id));
            }
        }
    }

    /// Whether the run plays in a profile of `id`'s own that is not vanilla-compatible, as `api::profiles` chose it at
    /// `game_init` (spec 9.6): half of whether a mod's content stage may declare flags of the game's own save
    /// (`content.flag`'s `saved: true`, a patch's bool64 flags), its grant of `save.flags` the other. The content stage
    /// passes both to [`Services::content_begin`]'s `allow_saved`, so a game started without the profile never writes
    /// such a flag into the player's own saves.
    #[must_use]
    pub fn plays_in_flags_profile(&self, id: &str) -> bool {
        let saves = self.saves.borrow();
        let p = &saves.profile;
        p.folder.is_some() && !p.vanilla_compatible && p.owners.contains_key(id)
    }
}

impl StorageSavesApi for Services {
    fn profile(&self, cx: &mut CallCx<'_>, name: &str) -> ApiResult<bool> {
        // ("": the mod's base profile)
        let name = Some(name).filter(|n| !n.is_empty());
        let m = self.manifest_of(cx)?;
        if !crate::profiles::ProfileMod::of(&m).own_profile() {
            return Err(ApiError::context(
                "the mod plays in the player's own saves: declare saves = \"separate\" in mod.toml for profiles of \
                 its own",
            ));
        }
        if let Some(n) = name {
            crate::profiles::check_name(n).map_err(ApiError::argument)?;
        }
        let id = cx.mod_id.as_str();
        let run = self.saves.borrow();
        let (Some(base), Some(dir)) = (run.base.as_deref(), run.dir()) else {
            return Err(ApiError::context("the game has no saves folder in this run"));
        };
        let (mut names, newer) = crate::profiles::read_names(&*self.disk, base);
        if newer {
            return Err(ApiError::context(format!(
                "{} is a newer Longshot's, kept as it is: the name cannot be changed here",
                crate::profiles::NAMES_FILE
            )));
        }
        let changed = match name {
            Some(n) => names.insert(id.to_owned(), n.to_owned()).as_deref() != Some(n),
            None => names.remove(id).is_some(),
        };
        // (a small file, on a call a mod makes when the player picks a seed: written at once, whole or not at all)
        let text = crate::profiles::names_text(&names);
        if changed
            && !(self.disk.make_dirs(&dir)
                && self.disk.write_atomic(&dir.join(crate::profiles::NAMES_FILE), text.as_bytes()))
        {
            return Err(ApiError::context("the profile's name could not be written to the saves folder"));
        }
        let now = run.profile.owners.get(id).cloned().flatten();
        Ok(run.profile.owners.contains_key(id) && now.as_deref() == name)
    }

    fn current(&self, cx: &mut CallCx<'_>) -> ApiResult<SaveProfile> {
        let run = self.saves.borrow();
        let p = &run.profile;
        Ok(SaveProfile {
            id: p.id().to_owned(),
            separate: p.folder.is_some(),
            vanilla_compatible: p.vanilla_compatible,
            name: p.owners.get(cx.mod_id.as_str()).cloned().flatten(),
        })
    }
    fn start(&self, _cx: &mut CallCx<'_>) -> ApiResult<SaveStart> {
        Ok(crate::save_start::start_here())
    }
    fn slots(&self, _cx: &mut CallCx<'_>) -> ApiResult<Vec<SaveSlot>> {
        let run = self.saves.borrow();
        let Some(base) = run.base.as_deref() else { return Ok(Vec::new()) };
        let root = match run.profile.folder.as_deref() {
            Some(folder) => crate::profiles::profiles_dir(base).join(folder),
            None => base.to_path_buf(),
        };
        Ok(crate::save_start::slots(&root, &mut self.play_times.borrow_mut())
            .into_iter()
            .map(|s| SaveSlot {
                slot: i64::from(s.slot),
                saved_at: i64::try_from(s.saved_at).unwrap_or(i64::MAX),
                play_time: s.play_time.map(i64::from),
            })
            .collect())
    }
    fn title_skip(&self, _cx: &mut CallCx<'_>) -> ApiResult<TitleSkip> {
        Ok(crate::title_skip::state())
    }
}

impl Services {
    /// `settings.get("<mod>:<id>")`: another mod's setting the mod's `reads` lists, read only; null while that mod
    /// does not run (or declares no such setting now).
    fn setting_of_other(&self, cx: &CallCx<'_>, m: &ModManifest, read: &str) -> ApiResult<Json> {
        if !m.reads.iter().any(|r| r == read) {
            return Err(ApiError::new(
                crate::error::ErrorClass::UnknownName,
                format!(
                    "settings.get(\"{read}\"): another mod's setting is read only when mod.toml's \"reads\" lists it"
                ),
            ));
        }
        if !self.holds_p(cx.mod_id, Permission::SettingsRead) {
            return Err(ApiError::permission(Permission::SettingsRead.name()));
        }
        let Some((other, key)) = read.split_once(':') else { return Json::parse("null") };
        let text = match self.manifest(other) {
            Some(om) => self.settings.borrow().other_value(&self.storage.borrow(), other, Some(&om), key),
            None => self.settings.borrow().other_value(&self.storage.borrow(), other, None, key),
        };
        Json::parse(text.as_deref().unwrap_or("null"))
    }
}

impl SettingsApi for Services {
    fn get(&self, cx: &mut CallCx<'_>, id: &str) -> ApiResult<Json> {
        let m = self.manifest_of(cx)?;
        if id.contains(':') {
            return self.setting_of_other(cx, &m, id);
        }
        let text = if cx.context == Context::Content {
            // (the content stage: before the game, no main thread; read only)
            self.settings.borrow().value(&self.storage.borrow(), cx.mod_id.as_str(), &m, id)?
        } else {
            let main = cx.main()?;
            self.settings.borrow().get(main, &self.storage.borrow(), cx.mod_id.as_str(), &m, id)?
        };
        Json::parse(&text)
    }

    fn set(&self, cx: &mut CallCx<'_>, id: &str, value: &Json) -> ApiResult<()> {
        let main = cx.main()?;
        let m = self.manifest_of(cx)?;
        let v = value.to_value()?;
        let mut storage = self.storage.borrow_mut();
        self.settings.borrow_mut().set(main, &mut storage, cx.mod_id.as_str(), &m, id, &v)
    }

    fn set_hints(&self, cx: &mut CallCx<'_>, id: &str, hints: &Json) -> ApiResult<()> {
        cx.main()?;
        let m = self.manifest_of(cx)?;
        let hints = match hints.to_value()? {
            J::Null => None,
            J::Array(a) => Some(
                a.iter()
                    // (each checked as mod.toml's hints are, by the settings: Settings::script_set_hints)
                    .map(|h| {
                        h.as_str()
                            .map(str::to_owned)
                            .ok_or_else(|| ApiError::argument(format!("setHints(\"{id}\"): a list of texts, or null")))
                    })
                    .collect::<ApiResult<Vec<String>>>()?,
            ),
            _ => return Err(ApiError::argument(format!("setHints(\"{id}\"): a list of texts, or null"))),
        };
        self.settings.borrow_mut().script_set_hints(cx.mod_id.as_str(), &m, id, hints.as_deref())
    }

    fn set_locked(&self, cx: &mut CallCx<'_>, id: &str, why: &Json) -> ApiResult<()> {
        cx.main()?;
        let m = self.manifest_of(cx)?;
        let why = match why.to_value()? {
            J::Null => None,
            J::String(w) => Some(w),
            _ => return Err(ApiError::argument(format!("setLocked(\"{id}\"): why is a text, or null"))),
        };
        self.settings.borrow_mut().script_set_locked(cx.mod_id.as_str(), &m, id, why.as_deref())
    }
}

impl PermissionsApi for Services {
    fn has(&self, cx: &mut CallCx<'_>, permission: &str) -> ApiResult<bool> {
        Ok(self.perms.borrow().has(cx.mod_id.as_str(), permission))
    }

    fn request(&self, cx: &mut CallCx<'_>, permission: &str, promise: Promise) -> ApiResult<()> {
        let main = cx.main()?;
        let m = self.manifest_of(cx)?;
        self.perms.borrow_mut().request(main, cx.mod_id.as_str(), &m, permission, promise)
    }
}

#[cfg(test)]
mod tests {
    use std::collections::{BTreeMap, BTreeSet};
    use std::path::Path;

    use game_sites::MainThread;

    use super::*;
    use crate::call::{CallHost, HeapCharge, HeapCounter, ModId};
    use crate::disk::{Disk, MemDisk};
    use crate::error::ErrorClass;
    use crate::manifest::{Reader, parse};
    use crate::perms::Grants;
    use crate::profiles::{self, ProfileMod, Run};
    use crate::value::{CallbackId, Value};

    /// The content stage's half of save.flags: a mod's saved flags only in its own profile that is not
    /// vanilla-compatible; the player's saves (the default profile), or a profile it does not own, never.
    #[test]
    fn saved_flags_go_only_into_the_mods_own_profile() {
        use crate::profiles::Profile;
        let services = Services::for_tests(Arc::new(MemDisk::new()));
        assert!(!services.plays_in_flags_profile("mooki/chests"), "the player's own saves");
        let mut owners = BTreeMap::new();
        owners.insert("mooki/chests".to_owned(), None);
        let profile = Profile { folder: Some("mooki~chests".into()), owners, vanilla_compatible: false };
        services.set_saves(Run { base: Some("/u".into()), profile: profile.clone() });
        assert!(services.plays_in_flags_profile("mooki/chests"));
        assert!(!services.plays_in_flags_profile("other/mod"), "a profile it does not own");
        services.set_saves(Run { base: Some("/u".into()), profile: Profile { vanilla_compatible: true, ..profile } });
        assert!(!services.plays_in_flags_profile("mooki/chests"), "a vanilla-compatible profile");
    }

    struct Host(Arc<HeapCounter>);

    impl CallHost for Host {
        fn promise(&mut self) -> Promise {
            unreachable!("no call here makes a promise")
        }
        fn call_now(&mut self, _cb: CallbackId) -> ApiResult<Value> {
            Err(ApiError::host("none"))
        }
        fn keep(&mut self, _cb: CallbackId) {}
        fn release(&mut self, _cb: CallbackId) {}
        fn charge(&mut self, bytes: usize) -> Option<HeapCharge> {
            HeapCharge::take(&self.0, bytes)
        }
        fn fault(&mut self, _at: &str, _what: &str) {}
    }

    fn man(id: &str, saves: &str, perms: &str) -> Arc<ModManifest> {
        let t = format!(
            "{{\"id\":\"{id}\",\"name\":\"M\",\"version\":\"1.0.0\",\"api\":\"0.1\",\"runtime\":\"js\",\"entry\":\"m.js\",\
             \"saves\":\"{saves}\",\"permissions\":[{perms}]}}"
        );
        Arc::new(parse(t.as_bytes(), Reader::Player).unwrap())
    }

    /// Services over a disk with these mods, playing in the profile their manifests choose with the names on the disk.
    fn services(disk: &Arc<MemDisk>, mods: &[(&str, &str, &str)]) -> Services {
        let mut s = Services::for_tests(Arc::clone(disk) as Arc<dyn Disk>);
        let base = Path::new("/u");
        let mut pm = Vec::new();
        for (id, saves, perms) in mods {
            let m = man(id, saves, perms);
            pm.push(ProfileMod::of(&m));
            s.set_manifest(&ModId::new(*id), Some(m));
        }
        let (names, _) = profiles::read_names(&**disk, base);
        s.set_saves(Run { base: Some(base.into()), profile: profiles::choose(&pm, &names) });
        s
    }

    fn call<R>(s: &Services, id: &str, f: impl FnOnce(&Services, &mut CallCx<'_>) -> R) -> R {
        let main = MainThread::for_tests();
        let me = ModId::new(id);
        let mut host = Host(HeapCounter::new(1 << 20));
        let mut cx = CallCx::on_main(&main, &me, &mut host);
        f(s, &mut cx)
    }

    /// `setHints` takes the hints `mod.toml` takes: a line break kept (the help box shows it), any other control
    /// character refused.
    #[test]
    fn set_hints_takes_line_breaks_and_no_other_control_character() {
        let s = services(&Arc::new(MemDisk::new()), &[("a/hints", "shared", "")]);
        let hints = |t: &str| Json::parse(&serde_json::to_string(&[t]).unwrap()).unwrap();
        let e = call(&s, "a/hints", |s, cx| SettingsApi::set_hints(s, cx, "speed", &hints("a\u{7}b"))).unwrap_err();
        assert_eq!(e.class, ErrorClass::Argument, "{e:?}");
        // (a line break passes the text's check: what refuses it here is the setting, which this mod does not declare)
        let e = call(&s, "a/hints", |s, cx| SettingsApi::set_hints(s, cx, "speed", &hints("a\nb"))).unwrap_err();
        assert_eq!(e.class, ErrorClass::UnknownName, "{e:?}");
    }

    #[test]
    fn a_separate_mod_names_its_profile_for_the_next_start() {
        let disk = Arc::new(MemDisk::new());
        let mods = [("a/rando", "separate", ""), ("b/shared", "shared", "")];
        let s = services(&disk, &mods);
        let cur = call(&s, "a/rando", StorageSavesApi::current).unwrap();
        assert_eq!((cur.id.as_str(), cur.separate, cur.vanilla_compatible), ("a~rando", true, true));
        assert_eq!(cur.name, None);
        // (a seed's name: kept on the disk, not the profile of this run)
        assert_eq!(call(&s, "a/rando", |s, cx| s.profile(cx, "seed-12")), Ok(false));
        assert_eq!(call(&s, "a/rando", |s, cx| s.profile(cx, "")), Ok(true), "its base: the one playing now");
        assert_eq!(call(&s, "a/rando", |s, cx| s.profile(cx, "seed-12")), Ok(false));
        let names = profiles::read_names(&*disk, Path::new("/u")).0;
        assert_eq!(names, BTreeMap::from([("a/rando".to_owned(), "seed-12".to_owned())]));
        // (the next start plays in it)
        let s = services(&disk, &mods);
        let cur = call(&s, "a/rando", StorageSavesApi::current).unwrap();
        assert_eq!((cur.id.as_str(), cur.name.as_deref()), ("a~rando@seed-12", Some("seed-12")));
        assert_eq!(call(&s, "a/rando", |s, cx| s.profile(cx, "seed-12")), Ok(true));
        // (the shared mod sees the same profile, and has none of its own to name)
        let cur = call(&s, "b/shared", StorageSavesApi::current).unwrap();
        assert_eq!((cur.id.as_str(), cur.name), ("a~rando@seed-12", None));
        let e = call(&s, "b/shared", |s, cx| s.profile(cx, "x")).unwrap_err();
        assert_eq!(e.class, ErrorClass::Context);
        let e = call(&s, "a/rando", |s, cx| s.profile(cx, "../up")).unwrap_err();
        assert_eq!(e.class, ErrorClass::Argument);
    }

    #[test]
    fn the_players_own_saves_are_the_default_profile() {
        let disk = Arc::new(MemDisk::new());
        let s = services(&disk, &[("b/shared", "shared", "\"storage\"")]);
        let cur = call(&s, "b/shared", StorageSavesApi::current).unwrap();
        assert_eq!((cur.id.as_str(), cur.separate, cur.vanilla_compatible), ("default", false, true));
        assert!(disk.list(Path::new("/u/save")).is_none(), "nothing of a profile written beside the player's saves");
    }

    /// `saves.slots()` gives each slot's number, its save's time and the seconds played its `progress.sav` holds, read
    /// from the saves folder of the run (the player's own saves here: the default profile).
    #[test]
    fn each_slot_listed_gives_its_saves_play_time() {
        let base = std::env::temp_dir().join(format!("longshot-store-slots-{}", std::process::id()));
        let put = |slot: &str, bytes: &[u8]| {
            let dir = base.join("save").join(crate::save_start::ACCOUNT).join(slot);
            std::fs::create_dir_all(&dir).unwrap();
            std::fs::write(dir.join("progress.sav"), bytes).unwrap();
        };
        let played = progress::hash(crate::save_start::PLAY_SECOND.as_bytes());
        put("slot_00", &progress::blank_save(&[(played, 4242)], &[]));
        put("slot_12", b"save");
        let s = Services::for_tests(Arc::new(MemDisk::new()));
        s.set_saves(Run { base: Some(base.clone()), ..Run::default() });
        let slots = call(&s, "b/shared", StorageSavesApi::slots);
        let _ = std::fs::remove_dir_all(&base);
        let slots = slots.unwrap();
        assert_eq!(slots.iter().map(|s| (s.slot, s.play_time)).collect::<Vec<_>>(), [(0, Some(4242)), (6, None)]);
        assert!(slots.iter().all(|s| s.saved_at > 0), "each with its file's time");
    }

    #[test]
    fn saved_flags_are_allowed_only_in_a_profile_that_is_not_vanilla_compatible() {
        let disk = Arc::new(MemDisk::new());
        let s = services(&disk, &[("f/flags", "shared", "\"save.flags\""), ("b/shared", "shared", "")]);
        let cur = call(&s, "f/flags", StorageSavesApi::current).unwrap();
        assert_eq!((cur.id.as_str(), cur.vanilla_compatible), ("f~flags", false));
        assert!(s.plays_in_flags_profile("f/flags"));
        assert!(!s.plays_in_flags_profile("b/shared"), "not its profile");
        // (a game whose profile was not chosen, as a test's: the player's own saves, never a flag of a mod's)
        s.set_saves(Run::default());
        assert!(!s.plays_in_flags_profile("f/flags"));
    }

    /// A manifest with one shared switch, `entry` its code (`None`: a mod with no code), `needs` its dependency.
    fn flags_man(id: &str, entry: Option<&str>, needs: Option<&str>) -> Arc<ModManifest> {
        let entry = entry.map(|e| format!(",\"runtime\":\"js\",\"entry\":\"{e}\"")).unwrap_or_default();
        let deps = needs.map(|d| format!(",\"dependencies\":[\"{d}\"]")).unwrap_or_default();
        let t = format!(
            "{{\"id\":\"{id}\",\"name\":\"M\",\"version\":\"1.0.0\",\"api\":\"0.3\"{entry}{deps},\
             \"permissions\":[\"storage\"],\"saveFlags\":[{{\"id\":\"doorOpen\",\"kind\":\"switch\",\"shared\":true}}]}}"
        );
        Arc::new(parse(t.as_bytes(), Reader::Player).unwrap())
    }

    /// A mod with no code loaded in this run (a campaign's data-only root) has its shared flags reached by the mods
    /// joined to it, as a running one's: `Services::loaded_in_run`, the one rule. A mod with code that stopped, or a
    /// mod with no code that is not loaded, is `NotAvailableError`.
    #[test]
    fn a_mod_with_no_code_loaded_in_this_run_has_its_flags_reached() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(Arc::new(MemDisk::new()));
        let (root, sys, coded) = (ModId::new("c/root"), ModId::new("c/sys"), ModId::new("c/coded"));
        s.set_manifest(&root, Some(flags_man("c/root", None, None)));
        let sm = flags_man("c/sys", Some("m.js"), Some("c/root"));
        s.mod_starting(&main, &sys, &sm, &Grants::from_names(["storage"]), false);
        let of = |s: &Services| call(s, "c/sys", |s, cx| StorageSaveFlagsApi::of(s, cx, "c/root"));
        // (on, its manifest known, but not loaded yet: as a mod that is off)
        assert_eq!(of(&s).unwrap_err().class, ErrorClass::NotAvailable);
        assert!(!s.runs(&root) && !s.loaded_in_run(&root));
        s.set_loaded_without_code(&main, [root.clone()].into());
        assert!(!s.runs(&root), "a mod with no code never runs");
        assert!(s.loaded_in_run(&root));
        let h = of(&s).unwrap();
        assert_eq!(call(&s, "c/sys", |s, cx| SaveFlagsOfApi::get(s, cx, h, "doorOpen")), Ok(0));
        call(&s, "c/sys", |s, cx| SaveFlagsOfApi::set(s, cx, h, "doorOpen", 1)).unwrap();
        assert_eq!(call(&s, "c/sys", |s, cx| SaveFlagsOfApi::get(s, cx, h, "doorOpen")), Ok(1));
        // (the change kept to be told: its own mod has no code, the mods joined to it are told)
        let changes = s.storage.get_mut().take_flag_changes(&main);
        assert_eq!(
            changes.iter().map(|c| (c.owner.as_str(), c.name.as_str(), c.value)).collect::<Vec<_>>(),
            [("c/root", "doorOpen", 1)]
        );
        // (switched off: not loaded any more)
        s.set_loaded_without_code(&main, BTreeSet::new());
        assert_eq!(of(&s).unwrap_err().class, ErrorClass::NotAvailable);
        // (a mod with code: reached while it runs, NotAvailable once it stopped)
        let cm = flags_man("c/coded", Some("m.js"), Some("c/sys"));
        s.mod_starting(&main, &coded, &cm, &Grants::from_names(["storage"]), false);
        assert!(call(&s, "c/sys", |s, cx| StorageSaveFlagsApi::of(s, cx, "c/coded")).is_ok());
        s.mod_stopped(&main, &coded);
        assert!(!s.loaded_in_run(&coded), "a mod with code that stopped is not loaded");
        let e = call(&s, "c/sys", |s, cx| StorageSaveFlagsApi::of(s, cx, "c/coded")).unwrap_err();
        assert_eq!(e.class, ErrorClass::NotAvailable, "{e:?}");
    }
    /// A mod with no code never starts, so no start opens its storage: it is opened when the mod is counted loaded, at
    /// its manifest's version, before its flags are reached. A slot that a newer version of it wrote is then refused
    /// and kept as it is (`NewerDataError`, read or set, to the mods joined to it), as a running mod's is; a slot of its
    /// own version is read, and what it writes is stamped with its version (a store first made by a flag's read would
    /// take the newer data and write it again as version 0.0.0).
    #[test]
    fn a_mod_with_no_code_has_its_storage_opened_at_its_version_and_a_newer_versions_slot_refused() {
        use crate::storage::Note;
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let slot = |n: i32| format!("/u/modstore/save/default/slot_{n:02}/c~root.json");
        let file = |ver: &str, n: i32| {
            format!(
                "{{\"format\":1,\"mod\":\"c/root\",\"modVersion\":\"{ver}\",\"scope\":\"save\",\"slot\":{n},\
                 \"dataVersion\":0,\"data\":{{\n\"\":{{\"doorOpen\":1}}\n}}}}\n"
            )
        };
        disk.put(slot(3), file("2.0.0", 3));
        disk.put(slot(4), file("1.0.0", 4));
        let mut s = Services::for_tests(Arc::clone(&disk) as Arc<dyn crate::disk::Disk>);
        let mut j = crate::journal::Journal::new();
        let (root, sys) = (ModId::new("c/root"), ModId::new("c/sys"));
        s.set_manifest(&root, Some(flags_man("c/root", None, None)));
        let sm = flags_man("c/sys", Some("m.js"), Some("c/root"));
        s.mod_starting(&main, &sys, &sm, &Grants::from_names(["storage"]), false);
        assert_eq!(s.storage.borrow().attached_at("c/root"), None, "not loaded: no store");
        s.set_loaded_without_code(&main, [root.clone()].into());
        assert_eq!(s.storage.borrow().attached_at("c/root"), Some(crate::manifest::version::Version::new(1, 0, 0)));
        let h = call(&s, "c/sys", |s, cx| StorageSaveFlagsApi::of(s, cx, "c/root")).unwrap();
        let load = |s: &mut Services, j: &mut crate::journal::Journal, n: i32| {
            s.storage.get_mut().notes().note(Note::Read(n));
            s.storage.get_mut().frame(&main, 0, Some(false), j);
        };
        // (the game loads the slot the newer version wrote)
        load(&mut s, &mut j, 3);
        let e = call(&s, "c/sys", |s, cx| SaveFlagsOfApi::get(s, cx, h, "doorOpen")).unwrap_err();
        assert_eq!(e.class, ErrorClass::NewerData, "{e:?}");
        assert_eq!(e.fields, [Some("save".into()), Some("2.0.0".into())]);
        let e = call(&s, "c/sys", |s, cx| SaveFlagsOfApi::set(s, cx, h, "doorOpen", 0)).unwrap_err();
        assert_eq!(e.class, ErrorClass::NewerData, "{e:?}");
        assert_eq!(s.storage.get_mut().take_flag_changes(&main), vec![], "nothing changed, nothing to tell");
        // (a save into it keeps the newer version's file as it is)
        s.storage.get_mut().notes().note(Note::Request);
        s.storage.get_mut().frame(&main, 0, Some(false), &mut j);
        s.storage.get_mut().notes().note(Note::Written(3));
        s.storage.get_mut().frame(&main, 0, Some(false), &mut j);
        assert!(s.storage.borrow().wait_written(5_000_000_000));
        assert_eq!(disk.text(slot(3)), Some(file("2.0.0", 3)), "never written over");
        // (its own version's slot: read, set, and saved as its version's)
        load(&mut s, &mut j, 4);
        assert_eq!(call(&s, "c/sys", |s, cx| SaveFlagsOfApi::get(s, cx, h, "doorOpen")), Ok(1));
        call(&s, "c/sys", |s, cx| SaveFlagsOfApi::set(s, cx, h, "doorOpen", 0)).unwrap();
        s.storage.get_mut().notes().note(Note::Request);
        s.storage.get_mut().frame(&main, 0, Some(false), &mut j);
        s.storage.get_mut().notes().note(Note::Written(4));
        s.storage.get_mut().frame(&main, 0, Some(false), &mut j);
        assert!(s.storage.borrow().wait_written(5_000_000_000));
        let saved = disk.text(slot(4)).unwrap();
        assert!(saved.contains("\"modVersion\":\"1.0.0\"") && saved.contains("\"doorOpen\":0"), "{saved}");
    }
}
