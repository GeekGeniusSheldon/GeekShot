use std::collections::BTreeMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};

use api::ModId;
use api::disk::MemDisk;
use api::journal::{Ask, FlagKind, UndoGame};
use api::manifest::{Reader, file, parse};
use api::perms::Grants;
use api::services::Services;
use api::services::gfx_programs::{HOOKS_MAX, HOOKS_PER_MOD};
use api::services::host::{GameMemory, Hosts, MemPart, ProgramHook, ProgramSink};
use api::settings::{SettingValue, Store};
use game_core::locations::{Location, fake as locations};
use game_sites::MainThread;

use super::*;

const ROOT: u64 = 0x1000_0000;
const EFFECTS: u64 = ROOT + 0x1000;
const MANAGER: u64 = ROOT + 0x2000;
const REPLACEMENT: u64 = ROOT + 0x3000;
const ROOT_SLOT: u64 = ROOT + 0x4000;
const MANAGER_VTABLE: u64 = ROOT + 0x5000;

fn start_fluid_mod(services: &mut Services, main: &MainThread) -> (ModId, Grants) {
    let json = file::to_value(include_bytes!("../mod.toml")).unwrap().to_string();
    let manifest = Arc::new(parse(json.as_bytes(), Reader::System).unwrap());
    let id = ModId::new(manifest.id.as_str());
    let grants = Grants::default();
    services.mod_starting(main, &id, &manifest, &grants, true);
    (id, grants)
}

#[derive(Default)]
struct Memory {
    bytes: Mutex<BTreeMap<u64, u8>>,
    fail_write: AtomicBool,
}

impl Memory {
    fn put(&self, address: u64, bytes: &[u8]) {
        self.bytes.lock().unwrap().extend((address..).zip(bytes.iter().copied()));
    }

    fn set_pointer(&self, address: u64, value: u64) {
        self.put(address, &value.to_le_bytes());
    }

    fn enabled(&self, manager: u64) -> u8 {
        self.bytes.lock().unwrap()[&layout::ENABLED.addr(manager).unwrap()]
    }
}

impl GameMemory for Memory {
    fn part(&self, address: u64, len: u64) -> MemPart {
        let bytes = self.bytes.lock().unwrap();
        if (address..address + len).all(|a| bytes.contains_key(&a)) { MemPart::Heap } else { MemPart::Unmapped }
    }

    fn parts(&self) -> Vec<(u64, u64, MemPart)> {
        Vec::new()
    }

    fn copy_out(&self, address: u64, out: &mut [u8]) -> bool {
        let bytes = self.bytes.lock().unwrap();
        for (addr, value) in (address..).zip(out) {
            let Some(&v) = bytes.get(&addr) else { return false };
            *value = v;
        }
        true
    }

    fn copy_in(&self, address: u64, data: &[u8]) -> bool {
        assert!(layout::ENABLED.addr(MANAGER) == Some(address) || layout::ENABLED.addr(REPLACEMENT) == Some(address));
        assert_eq!(data.len(), 1);
        if self.fail_write.swap(false, Ordering::Relaxed) {
            return false;
        }
        self.put(address, data);
        true
    }

    fn main_base(&self) -> u64 {
        0
    }

    fn main_code_end(&self) -> u64 {
        0
    }

    fn heap_base(&self) -> u64 {
        ROOT
    }
}

#[test]
fn the_two_settings_keep_their_saved_keys_and_default_off() {
    let manifest = manifest();
    let [simulation, mist] = manifest.settings.as_ref() else { panic!("two fluid effect settings") };
    assert_eq!((simulation.key.as_ref(), mist.key.as_ref()), (FLUID_SIMULATION_OFF, "ground_mist_off"));
    for setting in [simulation, mist] {
        assert_eq!(setting.store, Store::Options);
        assert!(setting.preset_exempt);
        assert_eq!(setting.default, SettingValue::Bool(false));
        assert_eq!(setting.section.tab, "graphics");
        assert_eq!(setting.section.heading, "detail");
    }
}

fn game_memory() -> Arc<Memory> {
    locations::reset();
    let memory = Arc::new(Memory::default());
    memory.set_pointer(ROOT_SLOT, ROOT);
    memory.set_pointer(layout::EFFECTS.addr(ROOT).unwrap(), EFFECTS);
    memory.set_pointer(layout::MANAGER.addr(EFFECTS).unwrap(), MANAGER);
    memory.set_pointer(MANAGER, MANAGER_VTABLE);
    memory.put(layout::ENABLED.addr(MANAGER).unwrap(), &[1]);
    memory
}

#[test]
fn the_live_setting_stops_and_resumes_a_valid_manager() {
    let memory = game_memory();
    let main = MainThread::for_tests();
    let mut services = Services::for_tests(Arc::new(MemDisk::new()));
    services.set_hosts(Hosts { memory: Some(memory.clone()), ..Hosts::default() });
    let (id, grants) = start_fluid_mod(&mut services, &main);
    let mut cx = services.cx(&main, &id, grants);
    let mut fluid = FluidEffects::default();
    fluid.start(&mut cx).unwrap();

    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(MANAGER), 1);

    fluid.simulation_off = true;
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(MANAGER), 1, "the build has no effects root yet");
    locations::set(Location::fluidEffects_root, ROOT_SLOT);
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(MANAGER), 1, "the build has no fluid manager class yet");
    locations::set(Location::fluidEffects_managerVtable, MANAGER_VTABLE);
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(MANAGER), 0);
    fluid.simulation_off = false;
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(MANAGER), 1);

    // Clearing the stop still resumes a manager that was already stopped when we saw it.
    memory.put(layout::ENABLED.addr(MANAGER).unwrap(), &[0]);
    fluid.simulation_off = true;
    fluid.frame(&mut cx);
    memory.set_pointer(layout::MANAGER.addr(EFFECTS).unwrap(), REPLACEMENT);
    memory.set_pointer(REPLACEMENT, 0);
    memory.put(layout::ENABLED.addr(REPLACEMENT).unwrap(), &[0]);
    fluid.simulation_off = false;
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(REPLACEMENT), 0, "a different object is never written");

    memory.set_pointer(REPLACEMENT, MANAGER_VTABLE);
    memory.fail_write.store(true, Ordering::Relaxed);
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(REPLACEMENT), 0);
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(REPLACEMENT), 1, "the failed resume is retried");
    memory.put(layout::ENABLED.addr(REPLACEMENT).unwrap(), &[0]);
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(REPLACEMENT), 0, "a completed resume is applied once");
}

// Exercise the deferred undo pass too. A stale write can survive stop and land in the next frame.
impl UndoGame for &Memory {
    fn memory_read(&mut self, addr: u64, len: usize) -> Option<Vec<u8>> {
        let mut bytes = vec![0; len];
        self.copy_out(addr, &mut bytes).then_some(bytes)
    }

    fn memory_write(&mut self, addr: u64, bytes: &[u8]) -> bool {
        self.copy_in(addr, bytes)
    }

    fn flag_value(&mut self, _: u32, _: FlagKind) -> Option<i64> {
        unreachable!()
    }
    fn flag_write(&mut self, _: u32, _: FlagKind, _: i64) -> bool {
        unreachable!()
    }
    fn items_ready(&mut self) -> bool {
        false
    }
    fn items_held(&mut self, _: &str) -> u32 {
        unreachable!()
    }
    fn items_take(&mut self, _: &str, _: u32) -> Ask {
        unreachable!()
    }
    fn items_give(&mut self, _: &str, _: u32) -> Ask {
        unreachable!()
    }
    fn placement_value(&mut self, _: u64) -> Option<bool> {
        unreachable!()
    }
    fn placement_write(&mut self, _: u64, _: bool) -> bool {
        unreachable!()
    }
}

fn unload_after(change: impl FnOnce(&Memory, &mut FluidEffects, &mut ModCx<'_>)) -> Arc<Memory> {
    unload_with(change, |_, _| {})
}

fn unload_with(
    change: impl FnOnce(&Memory, &mut FluidEffects, &mut ModCx<'_>),
    before_unload: impl FnOnce(&mut Services, &MainThread),
) -> Arc<Memory> {
    let memory = game_memory();
    locations::set(Location::fluidEffects_root, ROOT_SLOT);
    locations::set(Location::fluidEffects_managerVtable, MANAGER_VTABLE);
    let main = MainThread::for_tests();
    let mut services = Services::for_tests(Arc::new(MemDisk::new()));
    services.set_hosts(Hosts { memory: Some(memory.clone()), ..Hosts::default() });
    let (id, grants) = start_fluid_mod(&mut services, &main);
    let mut cx = services.cx(&main, &id, grants.clone());
    let mut fluid = FluidEffects::default();
    fluid.start(&mut cx).unwrap();
    fluid.simulation_off = true;
    fluid.frame(&mut cx);
    assert_eq!(memory.enabled(MANAGER), 0);
    change(&memory, &mut fluid, &mut cx);
    before_unload(&mut services, &main);
    fluid.stop(&mut services.cx(&main, &id, grants));
    services.mod_stopped(&main, &id);
    services.journal.get_mut().frame(&main, 1, &mut memory.as_ref());
    memory
}

#[test]
fn unloading_leaves_a_replaced_manager_and_the_reused_allocation_alone() {
    let memory = unload_after(|mem, _, _| {
        mem.set_pointer(layout::MANAGER.addr(EFFECTS).unwrap(), REPLACEMENT);
        mem.set_pointer(REPLACEMENT, MANAGER_VTABLE);
        mem.put(layout::ENABLED.addr(REPLACEMENT).unwrap(), &[0]);
    });
    assert_eq!(memory.enabled(MANAGER), 0, "the old address is no longer the current manager");
    assert_eq!(memory.enabled(REPLACEMENT), 0, "the mod never changed the replacement");
    let reused = unload_after(|mem, _, _| mem.set_pointer(MANAGER, 0));
    assert_eq!(reused.enabled(MANAGER), 0, "the same address now holds a different class");
    let returned = unload_after(|mem, fluid, cx| {
        mem.set_pointer(ROOT_SLOT, 0);
        fluid.frame(cx);
        mem.set_pointer(ROOT_SLOT, ROOT);
    });
    assert_eq!(returned.enabled(MANAGER), 0, "an observed lifetime gap invalidates the old undo");
}

#[test]
fn unloading_restores_only_the_current_manager_while_it_still_holds_the_mods_value() {
    assert_eq!(unload_after(|_, _, _| {}).enabled(MANAGER), 1);
    let changed = unload_after(|mem, _, _| mem.put(layout::ENABLED.addr(MANAGER).unwrap(), &[2]));
    assert_eq!(changed.enabled(MANAGER), 2);
    let memory = unload_after(|mem, fluid, cx| {
        mem.set_pointer(layout::MANAGER.addr(EFFECTS).unwrap(), REPLACEMENT);
        mem.set_pointer(REPLACEMENT, MANAGER_VTABLE);
        mem.put(layout::ENABLED.addr(REPLACEMENT).unwrap(), &[1]);
        fluid.frame(cx);
        assert_eq!(mem.enabled(REPLACEMENT), 0);
    });
    assert_eq!(memory.enabled(REPLACEMENT), 1);
    assert_eq!(memory.enabled(MANAGER), 0);
}

#[test]
fn unloading_cannot_undo_a_completed_resume_into_reused_memory() {
    let memory = unload_after(|mem, fluid, cx| {
        mem.set_pointer(layout::MANAGER.addr(EFFECTS).unwrap(), REPLACEMENT);
        mem.set_pointer(REPLACEMENT, MANAGER_VTABLE);
        mem.put(layout::ENABLED.addr(REPLACEMENT).unwrap(), &[0]);
        fluid.simulation_off = false;
        fluid.frame(cx);
        assert_eq!(mem.enabled(REPLACEMENT), 1);
        mem.set_pointer(REPLACEMENT, 0);
    });
    assert_eq!(memory.enabled(REPLACEMENT), 1);
}

#[test]
fn a_completed_resume_does_not_leave_a_stop_for_unload() {
    let memory = unload_after(|mem, fluid, cx| {
        fluid.simulation_off = false;
        fluid.frame(cx);
        assert_eq!(mem.enabled(MANAGER), 1);
    });
    assert_eq!(memory.enabled(MANAGER), 1);
    let stopped_by_game = unload_after(|mem, fluid, cx| {
        fluid.simulation_off = false;
        fluid.frame(cx);
        mem.put(layout::ENABLED.addr(MANAGER).unwrap(), &[0]);
    });
    assert_eq!(stopped_by_game.enabled(MANAGER), 0);
}

#[test]
fn a_failed_reapply_cannot_claim_a_later_stop_by_the_game() {
    let memory = unload_after(|mem, fluid, cx| {
        mem.put(layout::ENABLED.addr(MANAGER).unwrap(), &[1]);
        mem.fail_write.store(true, Ordering::Relaxed);
        fluid.frame(cx);
        assert_eq!(mem.enabled(MANAGER), 1);
        mem.put(layout::ENABLED.addr(MANAGER).unwrap(), &[0]);
    });
    assert_eq!(memory.enabled(MANAGER), 0);
}

#[test]
fn a_loaded_playthrough_cannot_inherit_the_old_managers_undo() {
    let memory = unload_with(
        |_, _, _| {},
        |services, main| {
            let old = services.storage.get_mut().save_serial();
            services.storage.get_mut().notes().note(api::storage::Note::Read(1));
            services.save_frame(main, 1, Some(false));
            assert_ne!(services.storage.get_mut().save_serial(), old);
        },
    );
    assert_eq!(memory.enabled(MANAGER), 0);
}

struct HookSink;

impl ProgramSink for HookSink {
    fn publish(&self, _: &[ProgramHook]) {}

    fn seen(&self, _: u64) -> Option<u64> {
        None
    }
}

#[test]
fn ground_mist_hides_when_hook_slots_become_free() {
    let main = MainThread::for_tests();
    let mut services = Services::for_tests(Arc::new(MemDisk::new()));
    services.set_hosts(Hosts { programs: Some(Arc::new(HookSink)), ..Hosts::default() });
    let (id, grants) = start_fluid_mod(&mut services, &main);
    let holders: Vec<_> =
        (0..HOOKS_MAX.div_ceil(HOOKS_PER_MOD)).map(|n| ModId::new(format!("tests/hook-holder-{n}"))).collect();
    let put_watch = |services: &Services, n: usize| {
        services.program_watch(&main, &holders[n / HOOKS_PER_MOD], "0000000000000010").unwrap()
    };
    let mut handles: Vec<_> = (0..HOOKS_MAX - 1).map(|n| put_watch(&services, n)).collect();

    let mut fluid = FluidEffects::default();
    {
        let mut cx = services.cx(&main, &id, grants.clone());
        fluid.start(&mut cx).unwrap();
        cx.settings().set(GROUND_MIST_OFF, &SettingValue::Bool(true)).unwrap();
        fluid.setting_changed(&mut cx, GROUND_MIST_OFF);
        assert!(fluid.mist_hooks.is_empty(), "one spare slot cannot hold all the mist hooks");
    }
    let spare = put_watch(&services, HOOKS_MAX - 1);
    services.program_hook_release(&holders[(HOOKS_MAX - 1) / HOOKS_PER_MOD], spare);
    for _ in 1..GROUND_MIST_PROGRAMS.len() {
        let n = handles.len() - 1;
        services.program_hook_release(&holders[n / HOOKS_PER_MOD], handles.pop().unwrap());
    }

    let mut cx = services.cx(&main, &id, grants);
    fluid.frame(&mut cx);
    assert_eq!(fluid.mist_hooks.len(), GROUND_MIST_PROGRAMS.len(), "a frame retries without changing the setting");
    cx.settings().set(GROUND_MIST_OFF, &SettingValue::Bool(false)).unwrap();
    fluid.setting_changed(&mut cx, GROUND_MIST_OFF);
    fluid.frame(&mut cx);
    assert!(fluid.mist_hooks.is_empty(), "clearing the setting releases the hooks");
    put_watch(&services, HOOKS_MAX - 1);
}
