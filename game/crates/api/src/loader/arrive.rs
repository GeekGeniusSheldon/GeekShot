//! Mods added to and removed from the profile while the game runs ([`Loader::sync_mods`]): a folder or a package of the
//! profile's `mods/`, and a source mod `profile.json` pins. The watch's notices and the builder's `profile_changed`
//! bring it here.
//!
//! A mod of scripts, or of data alone (files, ReShade presets, textures, Menu themes), joins the running game: its row
//! is switched at once, and neither it nor its leaving asks for a restart. One that brings anything a start makes ([`Loader::blocker`]) gets its row too, held until
//! the next start, with the restart offered. A removed mod of the first kind is stopped and its row dropped; one that
//! plays and cannot leave stays until the next start. A new version of a mod that is here (a changed `mod.toml`, a pin
//! moved) still waits for the next start.
//!
//! Rows are only added at the end and dropped, never reordered, and the tab's edits name a mod by id.

use std::path::Path;

use super::list::{ListMod, ModsList};
use super::{Found, Loader, Row, RowKind, State, log, trust, warn};
use crate::bindings::Permission;
use crate::call::ModId;
use crate::disk::EntryKind;
use crate::manifest;
use crate::services::Services;

/// The folders of a mod that say what it brings: with its manifest's bytes, what a late row that does not load is
/// compared by, so a copy still being made when it was first seen is read again.
const PARTS: [&str; 10] =
    ["romfs", "romfslite", "romfs_ext", "patches", "textures", "reshade", "exefs", "cheats", "native", "sites.toml"];

impl Loader {
    /// What keeps the row's mod from joining or leaving a running game (`None`: nothing does).
    pub(super) fn blocker(&self, i: usize) -> Option<&'static str> {
        let r = &self.rows[i];
        if !r.is_manifest() {
            return (!self.files_alone(r)).then_some("it is a mod of the emulators' layout");
        }
        let Some(m) = self.manifest(&r.id) else { return Some("its mod.toml cannot be read") };
        let has = |d: &str| self.has_folder(r, d);
        if r.fixed
            || r.code_hash.is_some()
            || !self.code_files(i).is_empty()
            || m.lists(Permission::Exefs)
            || ["exefs", "native", "cheats"].into_iter().any(has)
        {
            Some("it brings code for the game")
        } else if m.saves != manifest::Saves::Shared || !m.save_flags.is_empty() {
            Some("it changes how the game saves")
        } else if !m.game_languages.is_empty() {
            Some("it adds a game language")
        } else if self.data_only(r, &m) {
            None
        } else if r.files || m.content.is_some() || super::ROMFS_PARTS.into_iter().any(has) || has("patches") {
            Some("it changes the game's files")
        } else if m.lists(Permission::GfxTextures) && self.has_recipe(r) {
            Some("its recipe sizes what the game's start makes")
        } else if m.lists(Permission::GfxTextures) || has("textures") {
            Some("it replaces textures")
        } else if !m.has_script() {
            Some("it has no script, files, ReShade presets, textures or Menu themes")
        } else {
            None
        }
    }

    /// A manifest row's pin, grants and parts, from the profile's entry of it and the trust file.
    pub(super) fn listed_state(&mut self, i: usize, entry: Option<&ListMod>) {
        let id = self.rows[i].id.clone();
        let saved = self.saved_unsafe(&id);
        let mut granted = trust::granted(entry.and_then(|e| e.raw("granted")), saved.as_deref());
        let r = &mut self.rows[i];
        r.version = entry.and_then(|e| e.string("version")).flatten();
        if r.system {
            // (a system mod: granted what its manifest lists, whatever profile.json says, never pinned)
            r.version = None;
            granted = self.manifest(&id).map(|m| {
                let names: Vec<String> = m.all_permissions().map(|(p, _)| format!("\"{p}\"")).collect();
                format!("[{}]", names.join(","))
            });
        }
        if self.tests_on() && !self.rows[i].system {
            // (a mod tested is granted what its manifest lists, as the run asks; of the unsafe tier only what the
            // player's trust file grants it)
            let trusted = trust::names(&trust::granted(None, saved.as_deref()).unwrap_or_default());
            granted = self.manifest(&id).map(|m| {
                let names: Vec<String> = m
                    .all_permissions()
                    .filter(|(p, _)| {
                        let name = p.to_string();
                        !trust::is_unsafe(&name) || trusted.contains(&name)
                    })
                    .map(|(p, _)| format!("\"{p}\""))
                    .collect();
                format!("[{}]", names.join(","))
            });
        }
        // (the grants given unasked and the ones taken back, #4048: a system mod's and a tested one's are its manifest's)
        let extras = if self.rows[i].system || self.tests_on() {
            crate::perms::GrantExtras::default()
        } else {
            crate::perms::GrantExtras {
                unasked: entry.and_then(|e| e.raw("unasked")).map(str::to_owned),
                taken_back: entry.and_then(|e| e.raw("takenBack")).map(str::to_owned),
            }
        };
        let r = &mut self.rows[i];
        // (granted before, by the player or without asking: a new version that asks for more is an update)
        r.had_granted = granted.is_some() || extras.unasked.is_some();
        r.listed_granted = granted;
        r.listed_extras = extras;
        let path = r.path.clone();
        if matches!(r.kind, RowKind::Manifest { package: false })
            && [path.join("romfs"), path.join("romfslite"), path.join("romfs_ext"), path.join("patches")]
                .iter()
                .any(|p| self.cfg.disk.kind(p) == Some(EntryKind::Dir))
        {
            self.rows[i].files = true;
        }
        if self.manifest(&id).is_some_and(|m| m.lists(Permission::GfxShader)) {
            self.rows[i].reshade = self.has_folder(&self.rows[i], "reshade");
        }
    }

    /// What a mod folder or package at `path` looks like now.
    fn parts_sig(&self, path: &Path) -> u64 {
        let disk = &self.cfg.disk;
        let mut h = 0xcbf2_9ce4_8422_2325u64;
        let mut mix = |bytes: &[u8]| {
            for b in bytes {
                h = (h ^ u64::from(*b)).wrapping_mul(0x0100_0000_01b3);
            }
        };
        if disk.kind(path) == Some(EntryKind::File) {
            let (size, time) = disk.meta(path).unwrap_or((0, 0));
            mix(&size.to_le_bytes());
            mix(&time.to_le_bytes());
            return h;
        }
        mix(&disk.read(&path.join(manifest::file::NAME), super::MANIFEST_MAX).unwrap_or_default());
        for p in PARTS {
            mix(&[u8::from(disk.kind(&path.join(p)).is_some())]);
        }
        h
    }

    /// The profile's mods as a start would find them now, and the copies behind them (`None`: no profile).
    pub(super) fn look(&mut self) -> Option<(Vec<Row>, Vec<Found>)> {
        let dir = self.cfg.mods_dir()?;
        let mods_dir = self.cfg.disk.kind(&dir) == Some(EntryKind::Dir);
        let rows = std::mem::take(&mut self.rows);
        let found = self.found.len();
        let skipped = self.skipped.len();
        if mods_dir {
            self.find_mods(&dir, "", 0);
        }
        self.find_pins();
        self.merge_ids();
        let candidates = std::mem::replace(&mut self.rows, rows);
        let copies = self.found.split_off(found);
        self.skipped.truncate(skipped);
        Some((candidates, copies))
    }

    /// Whether the profile's list at `now` names other mods, versions or contents than the list as last read.
    pub(super) fn list_names_changed(&self, now: &ModsList) -> bool {
        let names = |l: &ModsList| {
            let mut v: Vec<(String, Option<String>, Option<String>)> = l
                .mods
                .iter()
                .map(|m| (m.id.clone(), m.raw("version").map(str::to_owned), m.raw("hash").map(str::to_owned)))
                .collect();
            v.sort();
            v
        };
        names(now) != names(&self.list)
    }

    /// The profile's mods looked at again while the game runs: those that left are taken out, those that came are
    /// added. Not when the folder is not watched (`HOS_MODS_WATCH=0`, a safe start, the test mode).
    pub(super) fn sync_mods(&mut self, services: &mut Services) {
        if !self.scanned || !self.watches() {
            return;
        }
        let Some(path) = self.cfg.list_path() else { return };
        let list = self.cfg.disk.read(&path, super::list::LIST_MAX - 1).ok().and_then(|t| ModsList::parse(&t).ok());
        self.reread_trust();
        let Some((candidates, copies)) = self.look() else { return };
        self.leave(list.as_ref());
        self.retire(services);
        let list = list.unwrap_or_else(|| self.list.clone());
        self.join(services, candidates, copies, &list);
        self.note_missing_pins(&list);
    }

    /// The profile's pins that have no row (the store does not hold them whole, or holds another mod): the start that
    /// fetches them is offered, as for a pin moved.
    fn note_missing_pins(&mut self, list: &ModsList) {
        if (self.cfg.switch)(crate::store_disk::SWITCH).is_none_or(|s| s.is_empty()) {
            return;
        }
        let missing: Vec<String> = list
            .mods
            .iter()
            .filter(|e| {
                let (version, hash) = (e.string("version").flatten(), e.string("hash").flatten());
                code_mods::pin_wanted(e.raw("path").is_some(), version.as_deref(), hash.as_deref()).is_some()
                    && self.row(&e.id).is_none()
            })
            .map(|e| e.id.clone())
            .collect();
        if missing != self.pins_missing {
            if !missing.is_empty() {
                warn(&format!(
                    "mods: the profile's mods cannot be read from the store now ({}): they load at the next start",
                    missing.join(", ")
                ));
            }
            self.pins_missing = missing;
            self.tab_dirty = true;
        }
    }

    /// The rows whose mod is gone from the profile (or, added late and not loading, reads otherwise now): marked to be
    /// dropped when it can leave the running game, else noted for the next start.
    fn leave(&mut self, list: Option<&ModsList>) {
        for i in 0..self.rows.len() {
            let r = &self.rows[i];
            if r.system || r.dev || r.gone || matches!(r.kind, RowKind::NativeSystem(_) | RowKind::ScriptSystem) {
                continue;
            }
            let present = if self.pinned(&r.path) {
                list.is_none_or(|l| l.entry(&r.id).is_some())
            } else {
                self.cfg.disk.kind(&r.path).is_some()
            };
            let in_play = r.running || self.row_loads(r);
            let id = r.id.clone();
            if present {
                if let Some(k) = self.removed_later.iter().position(|x| *x == id) {
                    self.removed_later.remove(k);
                    self.tab_dirty = true;
                }
                if !r.late || self.pinned(&r.path) || self.parts_sig(&r.path) == r.sig {
                    continue;
                }
                // (one that does not load is read again; one that joined is, once it brings what a start makes: its
                // copy was still being made)
                let joined = r.live;
                if joined && let Some(why) = self.blocker(i) {
                    log(&format!("mods: {id}: changed while the game runs: {why}, so it is taken out and read again"));
                } else if in_play {
                    continue;
                }
                let r = &mut self.rows[i];
                r.gone = true;
                if r.live {
                    r.switch_on = false;
                    self.switch_dirty = true;
                }
                self.tab_dirty = true;
                continue;
            }
            if !in_play || (r.live && r.hot) {
                log(&format!("mods: {id}: removed while the game runs"));
                let r = &mut self.rows[i];
                r.gone = true;
                if r.live {
                    r.switch_on = false;
                    self.switch_dirty = true;
                }
                self.tab_dirty = true;
            } else if !self.removed_later.contains(&id) {
                warn(&format!("mods: {id}: removed while the game runs: it stays until the next start"));
                self.removed_later.push(id);
                self.tab_dirty = true;
            }
        }
    }

    /// The rows marked gone that have stopped, dropped with what was kept of them. `true` when one was.
    pub(super) fn retire(&mut self, services: &mut Services) -> bool {
        let mut any = false;
        let mut i = 0;
        while i < self.rows.len() {
            let r = &self.rows[i];
            let busy = r.running || r.turning_off || (r.live && r.active());
            if !r.gone || busy {
                i += 1;
                continue;
            }
            let id = r.id.clone();
            let path = r.path.clone();
            services.perms.get_mut().withdraw(&id);
            services.claims.get_mut().undeclare(&id);
            services.set_manifest(&ModId::new(id.as_str()), None);
            self.watch.script(&id, None, None);
            self.watch.forget(&path);
            self.rows.remove(i);
            self.synced.retain(|s| s.0 != id);
            self.start_rows.retain(|s| s.0 != id);
            self.removed_later.retain(|x| *x != id);
            // (the copies stay in their places, which the rows' `chosen` count by, and name nothing)
            for f in self.found.iter_mut().filter(|f| f.id == id && !f.system) {
                f.id.clear();
                f.manifest = None;
            }
            self.tab_dirty = true;
            any = true;
        }
        any
    }

    /// The candidates whose id no row has, added at the end of the list.
    pub(super) fn join(&mut self, services: &mut Services, candidates: Vec<Row>, copies: Vec<Found>, list: &ModsList) {
        let first = self.rows.len();
        for mut row in candidates {
            if self.row(&row.id).is_some() {
                continue;
            }
            row.late = true;
            row.sig = self.parts_sig(&row.path);
            self.rows.push(row);
        }
        if self.rows.len() == first {
            return;
        }
        let new = first..self.rows.len();
        for f in copies {
            if new.clone().any(|i| self.rows[i].id == f.id) {
                self.found.push(f);
            }
        }
        for i in new.clone() {
            self.rows[i].from = self.copy_from(i);
            // (bound now, with the trust file as the loader holds it: what a change of its entry may take over)
            self.rows[i].bound_from = self.entry_from(i);
            let entry = list.entry(&self.rows[i].id).cloned();
            if let Some(e) = &entry {
                self.rows[i].enabled = e.enabled;
            } else if list.recorded() && !self.rows[i].is_manifest() {
                // (copied in since the folders' mods were written down: off, as a start reads it)
                self.rows[i].enabled = false;
            }
            if self.rows[i].is_manifest() {
                // (put in its group once every one of them has joined)
                let id = self.rows[i].id.clone();
                let pin = entry.as_ref().and_then(|e| e.string("version")).flatten();
                self.rows[i].loads_last = self.asks_last(&id, pin.as_deref());
                // (a yes given earlier in this run, to a copy of it that was removed since, in place of the entry's:
                // the trust file's unsafe grants are merged with it as with the entry's)
                let mut granting = entry;
                if let Some((id, g)) = self.granted_now.iter().find(|(id, _)| *id == self.rows[i].id) {
                    granting.get_or_insert_with(|| ListMod::new(id.clone(), false)).set_raw("granted", g.clone());
                }
                if let Some((id, e)) = self.extras_now.iter().find(|(id, _)| *id == self.rows[i].id) {
                    super::put_extras(granting.get_or_insert_with(|| ListMod::new(id.clone(), false)), e);
                }
                self.listed_state(i, granting.as_ref());
            }
        }
        self.code_status();
        self.exefs_status();

        // which of them join the running game
        let mut why: Vec<Option<String>> = new.clone().map(|i| self.blocker(i).map(str::to_owned)).collect();
        let broken: Vec<Option<String>> = new
            .clone()
            .map(|i| {
                let r = &self.rows[i];
                if !r.is_manifest() {
                    return None;
                }
                let bad = self.found.iter().find(|f| f.id == r.id && !f.ok()).map(|f| f.why.clone());
                bad.or_else(|| self.copies_clash(&r.id))
            })
            .collect();
        // (a mod that a held one needs is held with it, as at a start: its switch is not taken from under that one)
        loop {
            let mut changed = false;
            for k in 0..why.len() {
                if why[k].is_some() || broken[k].is_some() {
                    continue;
                }
                let id = self.rows[first + k].id.clone();
                let needed_by_held = (0..self.rows.len()).any(|j| {
                    let held = if j >= first { why[j - first].is_some() } else { !self.rows[j].live };
                    held && !self.rows[j].system
                        && self.row_manifest(&self.rows[j]).is_some_and(|m| {
                            m.dependencies.iter().any(|d| d.kind.needs() && !d.is_longshot() && d.id == id)
                        })
                });
                if needed_by_held {
                    why[k] = Some("a mod that needs it waits for the next start".to_owned());
                    changed = true;
                }
            }
            if !changed {
                break;
            }
        }

        for (k, (why, broken)) in why.into_iter().zip(broken).enumerate() {
            let i = first + k;
            let id = self.rows[i].id.clone();
            let manifest = self.row_manifest(&self.rows[i]);
            if self.rows[i].is_manifest() {
                services.perms.get_mut().listed(&id, self.rows[i].listed_granted.as_deref(), false);
                let e = &self.rows[i].listed_extras;
                services.perms.get_mut().listed_extras(&id, e.unasked.as_deref(), e.taken_back.as_deref());
                services.set_manifest(&ModId::new(id.as_str()), manifest.clone());
            }
            let r = &mut self.rows[i];
            r.switch_on = r.enabled;
            r.start_enabled = r.enabled;
            if let Some(broken) = broken {
                warn(&format!("mods: {id}: added while the game runs, not loaded: {broken}"));
                r.set(State::Broken, broken);
            } else if let Some(why) = why {
                warn(&format!("mods: {id}: added while the game runs: {why}, so it applies at the next start"));
                r.start_enabled = false;
                if r.is_manifest() {
                    r.set(State::Held, format!("added while the game runs, and {why}: it applies at the next start"));
                }
                // (not of the run's list: the restart that applies it is offered)
                self.synced.push((id, self.rows[i].enabled));
                continue;
            } else {
                log(&format!(
                    "mods: {id}: added while the game runs ({})",
                    if r.enabled { "on" } else { "off: switch it on in the Mods tab" }
                ));
                r.live = true;
                r.hot = true;
                if r.enabled {
                    self.switch_dirty = true;
                }
                let (path, package) = (r.path.clone(), r.kind == RowKind::Manifest { package: true });
                // (a mod of data alone may bring files: its folder's are watched; a script mod's never)
                let data = self.rows[i].kind == RowKind::Manifest { package: false }
                    && manifest.as_deref().is_some_and(|m| self.data_only(&self.rows[i], m))
                    || self.files_alone(&self.rows[i]);
                if !package && !self.pinned(&path) {
                    // (a mod of data alone: files that arrive rebuild the layers. Another's, or textures, that arrive in
                    // its folder later are a look at it again)
                    if data {
                        self.watch.content(&path, false);
                    } else {
                        self.watch.bare(&path);
                    }
                    if manifest.as_ref().is_some_and(|m| m.lists(Permission::GfxShader)) {
                        self.watch.reshade(&path);
                    }
                    if manifest.is_some_and(|m| m.lists(Permission::GfxTextures)) {
                        self.watch.textures(&path);
                    }
                }
            }
            self.synced.push((id.clone(), self.rows[i].enabled));
            let key = self.row_key(&self.rows[i]);
            self.start_rows.push((id, key));
        }
        // (a mod that joined goes above those that load last, as at a start: their files stay theirs. The order last
        // synced and the start's take the same place for it, so the join reads as no reorder of the player's)
        self.rows.sort_by_key(|r| r.loads_last);
        let last: Vec<&str> = self.rows.iter().filter(|r| r.loads_last).map(|r| r.id.as_str()).collect();
        self.synced.sort_by_key(|s| last.contains(&s.0.as_str()));
        self.start_rows.sort_by_key(|s| last.contains(&s.0.as_str()));
        self.tab_dirty = true;
    }
}
