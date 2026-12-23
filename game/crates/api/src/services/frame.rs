//! The services' frame: one call a phase ([`Services::frame`]) that steps every service in the order the C's loader
//! did (loader.c `on_frame`, `on_update`), firing the events of `bindings::EVENTS` in their phase's order, polling
//! game-core's watches and settling the Promises; and the generated `ApiServices`, the services as the thunks reach them.

use game_sites::{MainThread, Phase};

use crate::bindings::{ApiServices, EventId, Feature, Frame, Permission};
use crate::call::ModId;
use crate::script::ScriptHost;
use crate::value::ToValue;

use super::Services;
use super::writes::GameUndo;

impl Services {
    /// One phase of the game's frame (the acquire phase, once a game frame on the main thread): every service's step
    /// and every event, in the events' order (`frame` 0, `storage.save.loaded` 1, `update` 2, the items' and actors'
    /// 3 to 11, `settings.changed` 12, `settings.readChanged` 13, `permissions.changed` 14, the actions' and the pointer's 15 to 17,
    /// the game's
    /// moments 20 to 24, the system modules' 25 to 27, the save flags' changes 48), the filters at their points, the together step (calls between mods, their events and
    /// registries, the network's and the workers' deliveries), the writes asked this frame, and the frame's end (the
    /// rules' tables, the world's answers,
    /// the placed sounds, the passes and the world layer published). `dt`: the frame's seconds. The loader's own
    /// frame (`Loader::frame`: the Mods tab, starts, switches, the native mods' `frame`) runs before it.
    pub fn frame(&mut self, main: &MainThread, phase: Phase, frame: u64, dt: f64, scripts: &mut dyn ScriptHost) {
        match phase {
            Phase::Acquire => self.acquire(main, frame, dt, scripts),
        }
    }

    /// The frame's `frame` or `update` event, its payload (the frame's number and seconds) made only for a listener.
    fn fire_frame(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost, ev: EventId, dt: f64) {
        if scripts.listened(ev as u16) {
            let payload = Frame { frame: self.frame_no(), dt }.to_value();
            scripts.fire(main, self, ev as u16, &payload, None);
        }
    }

    fn acquire(&mut self, main: &MainThread, frame: u64, dt: f64, scripts: &mut dyn ScriptHost) {
        self.frame_no.set(frame);
        self.pause_menu_permissions();
        self.log_rings.set_frame(i64::try_from(frame).unwrap_or(i64::MAX));
        game_sites::cost_step!("services.frame_begin", scripts.frame_begin(main, frame));
        // (before any script runs or reads: Link's life and heart containers held to a write)
        game_sites::cost_step!("services.writes_frame", self.writes_frame_step(main));
        game_sites::cost_step!("services.resets", self.resets_step());
        // (the save's moments: the stores and the journal follow them)
        let on_title = game_core::state::read().map(|s| s.mode == game_core::state::Mode::Title);
        game_sites::cost_step!("services.save_frame", self.save_frame(main, host_sys::time::now_ns(), on_title));
        // (the answers settled since the last frame handed to their scripts)
        game_sites::cost_step!("services.settle", scripts.settle(main, self));
        // (each mod's UI events of the last frame to its onEvents, before the frame event)
        game_sites::cost_step!("services.ui_frame_begin", self.ui_frame_begin(main, scripts));
        game_sites::cost_step!("services.event_frame", self.fire_frame(main, scripts, EventId::GameFrame, dt));
        game_sites::cost_step!("services.text_shown", self.text_shown_step(main, scripts));
        let t = game_sites::cost::begin();
        for ev in self.loaded_events(main) {
            if let Some(n) = super::event_number(ev.path) {
                scripts.fire(main, self, n, &ev.payload, ev.to.as_ref());
            }
        }
        game_sites::cost::end("services.loaded_events", t);
        game_sites::cost_step!("services.timers", self.timers_step(main, dt, scripts));
        game_sites::cost_step!("services.event_update", self.fire_frame(main, scripts, EventId::GameUpdate, dt));
        game_sites::cost_step!("services.items", self.items_step(main, scripts));
        game_sites::cost_step!("services.actors", self.actors_step(main, scripts));
        game_sites::cost_step!("services.hooks", self.hooks_step(main, scripts));
        let t = game_sites::cost::begin();
        for ev in self.changed_events(main) {
            if let Some(n) = super::event_number(ev.path) {
                scripts.fire(main, self, n, &ev.payload, ev.to.as_ref());
            }
        }
        game_sites::cost::end("services.changed_events", t);
        game_sites::cost_step!("services.input", self.input_step(main, scripts));
        game_sites::cost_step!("services.pause_menu", self.pause_menu_step(main, scripts));
        game_sites::cost_step!("services.game_events", self.game_events_step(main, scripts));
        // (the system modules' events: the Insert menu's settings, the Mods tab; orders 25 to 28)
        game_sites::cost_step!("services.settings_host", self.settings_host_step(main, scripts));
        game_sites::cost_step!("services.mods_host", self.mods_host_step(main, scripts));
        // (actors.guarded at order 32; placement baseline resets at 34)
        game_sites::cost_step!("services.guarded", self.guarded_step(main, scripts));
        game_sites::cost_step!("services.item_checks_reset", self.items_checks_reset(main, scripts));
        // (the Progress catalogue's states read, a part a frame, and progress.changed at 35)
        game_sites::cost_step!("services.progress", self.progress_step(main, scripts));
        // (titleMenuButton.pressed at 36)
        game_sites::cost_step!("services.title_menu", self.title_menu_step(main, scripts));
        // (map.changed, map.focused and map.chosen at 37 to 39)
        game_sites::cost_step!("services.map", self.map_step(main, scripts));
        // (pause page exit, enter and footer presses at 40 to 42)
        game_sites::cost_step!("services.pause_pages", self.pause_pages_step(main, scripts));
        // (items.equipmentChanged at 43)
        game_sites::cost_step!("services.equipment", self.equipment_step(main, scripts));
        // (the Progress pages' values, while the menu is open with the Debug tools on; order 44)
        game_sites::cost_step!("services.progress_host", self.progress_host_step(main, scripts));
        // (storage.save.flagChanged at 48)
        game_sites::cost_step!("services.save_flags", self.save_flags_step(main, scripts));
        // (the calls between mods, their answers, events and registries, the network's and the workers' deliveries)
        game_sites::cost_step!("services.together", self.together_step(main, scripts));
        // (each mod's requestFlush once, in load order, after the together step)
        game_sites::cost_step!("services.ui_update_end", self.ui_update_end(main, scripts));
        // (after everything a mod's code ran this frame: the writes, in the order asked; then the journal's undos
        // asked. What an export, an event's listener or a flush asked to write is made in the same frame, as the C's
        // on_update had it)
        game_sites::cost_step!("services.writes_apply", self.writes_apply_step(main));
        game_sites::cost_step!("services.memory", self.memory_step(main));
        game_sites::cost_step!("services.actor_writes", self.actor_writes_step(main));
        let t = game_sites::cost::begin();
        let w = self.writes.get_mut();
        for r in self.journal.get_mut().frame(
            main,
            frame,
            &mut GameUndo { main, counters: &mut w.counters, life: &mut w.life, hearts: &mut w.hearts },
        ) {
            if r.left > 0 || r.waiting > 0 {
                host_sys::log::info(&format!(
                    "mod runtime: {}: undo: {} undone, {} left, {} waiting",
                    r.id, r.undone, r.left, r.waiting
                ));
            }
        }
        // (the grants whose gives an undo took back: queued again for their mods' next start)
        let back = self.journal.get_mut().grants_undone();
        if !back.is_empty() {
            self.items.get_mut().undone(&back);
        }
        game_sites::cost::end("services.journal", t);
        // (whether a block of Link's lock-on stands, after the update listeners and the undos: a stopped mod's blocks
        // gone with it; and the mods' preferred lock-on targets)
        game_sites::cost_step!("services.lock_on", self.lock_on_step(main));
        // (the mods' particle rules, a stopped mod's gone with it)
        game_sites::cost_step!("services.particles", self.particles_step(main));
        // (the hidden materials: what the mods' code and the undos asked this frame)
        game_sites::cost_step!("services.materials", self.materials_frame_step(main));
        // (the frame's end)
        game_sites::cost_step!("services.rules", self.rules_step(main));
        game_sites::cost_step!("services.title_skip", crate::title_skip::step(&mut game_core::call::OwnThread));
        game_sites::cost_step!(
            "services.save_now",
            game_core::save_now::step(&mut game_core::call::OwnThread, || self.storage.get_mut().save_receipt())
        );
        game_sites::cost_step!("services.world", self.world_step(main));
        // (the map layers that changed this frame handed to the game side)
        game_sites::cost_step!("services.map_layers", self.map_frame_end(main));
        game_sites::cost_step!("services.nav", self.nav_step(main));
        game_sites::cost_step!("services.audio_place", self.audio_place(main));
        game_sites::cost_step!("services.gfx", self.gfx_step(main));
        game_sites::cost_step!("services.programs", self.programs_step());
        game_sites::cost_step!("services.coat", self.coat_step(main, dt));
        game_sites::cost_step!("services.notices", self.notices_frame());
        game_sites::cost_step!("services.ui_frame_end", self.ui_frame_end(main));
        game_sites::cost_step!("services.frame_end", scripts.frame_end(main));
        game_sites::cost_step!("services.items_sync_watch", self.items_sync_watch(main, scripts));
    }
}

impl ApiServices for Services {
    fn granted(&self, mod_id: &ModId, permission: Permission) -> bool {
        self.perms.borrow().holds_p(mod_id.as_str(), permission)
    }

    fn has(&self, feature: Feature) -> bool {
        self.feature(feature)
    }
}
