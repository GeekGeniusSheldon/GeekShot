use super::*;
use api::settings::Store;

#[test]
fn grass_distances_choice_is_its_reach() {
    assert_eq!([0, 1, 2, 3].map(reach), [1.0, 2.0, 3.0, 4.0]);
    assert_eq!(reach(-1), 1.0, "a value no choice has: the game's");
    assert_eq!(reach(4), 1.0);
}

#[test]
fn the_manifest_names_its_site_and_its_sites_toml_defines_it() {
    // (the game picks between 16 compute programs that read the radius, 4 that cull its cells by it and 24 that draw
    // the blades with the fades: a hook on each program missed the ones it hadn't seen, and the blades flashed out on
    // the frames one ran, as on a sword swing in the Lost Woods, Kokiri Forest, the Sacred Forest Meadow and Zora's
    // River; the foliage view makes the three words for all of them, so the mod's site scales them there, before they
    // are copied to the GPU)
    let m = manifest();
    assert_eq!(m.sites.as_ref(), ["foliage.grassReach"], "the site where the foliage view has made the words");
    let table = std::fs::read_to_string(concat!(env!("CARGO_MANIFEST_DIR"), "/sites.toml")).unwrap_or_default();
    assert!(table.contains("name = \"foliage.grassReach\""), "the mod's sites.toml defines it");
}

/// The three words on a stack at `sp`, after [`scale_view`] at `reach` from the game's `words`.
fn scaled(reach: f32, words: [f32; 3]) -> [f32; 3] {
    use host_sys::fake;
    let sp = 0x9300_0000;
    fake::reset();
    fake::map(sp, 0x400);
    let at = [RADIUS, FADES[0], FADES[1]];
    for (o, v) in at.into_iter().zip(words) {
        assert!(mem::write(sp, o, v));
    }
    scale_view(sp, reach);
    at.map(|o| mem::read::<f32>(sp, o).expect("mapped"))
}

#[test]
fn the_radius_is_n_times_as_large_and_both_fades_n_times_as_far() {
    // (the game's words in Hyrule Field: the radius 22 m, the fades' reciprocals as the renderer's hooks logged them)
    let game = [22.0, 0.002_634_86, 0.001_442_08];
    for n in [2.0, 3.0, 4.0] {
        let [r, a, b] = scaled(n, game);
        assert_eq!(r, 22.0 * n, "{n}x: the radius");
        assert!((a * n - game[1]).abs() < 1e-9 && (b * n - game[2]).abs() < 1e-9, "{n}x: the fades {a} {b}");
    }
    assert_eq!(scaled(1.0, game), game, "Game's: nothing changes");
    assert_eq!(scaled(30.0_f32.recip(), [30.0, 0.5, 0.5])[0], 1.0, "any reach the site is given");
}

#[test]
fn a_word_that_is_no_positive_number_is_left() {
    let [r, a, b] = scaled(4.0, [0.0, f32::NAN, -1.0]);
    assert_eq!(r, 0.0);
    assert!(a.is_nan());
    assert_eq!(b, -1.0);
    assert_eq!(scaled(f32::NAN, [22.0, 0.5, 0.5]), [22.0, 0.5, 0.5], "no reach that is not a number");
}

#[test]
fn the_words_it_scales_are_the_stores_its_site_guards() {
    // (the handler finds the words by their places on the stack: the site's guards must check that the foliage view
    // stores them there, `str s<n>, [sp, #offset]`, or a build that moved them would be scaled in the wrong place)
    let table = include_str!("../sites.toml");
    let str_sp = |offset: u64, reg: u32| format!("{:08x}", 0xbd00_03e0 | ((offset as u32 / 4) << 10) | reg);
    for (offset, reg) in [(RADIUS, 0), (FADES[0], 20), (FADES[1], 21)] {
        let word = str_sp(offset, reg);
        assert!(
            table.contains(&format!("signature = \"{word}\"")),
            "a guard on {word} (str s{reg}, [sp, #{offset:#x}])"
        );
    }
}

#[test]
fn its_row_keeps_its_key_and_is_kept_in_the_options_file() {
    let m = manifest();
    assert_eq!(m.id, ID);
    assert_eq!(m.permissions.as_ref(), ["hooks.unsafe", "gfx.constants"]);
    let keys: Vec<&str> = m.settings.iter().map(|s| s.key.as_ref()).collect();
    assert_eq!(
        keys,
        [GRASS_DISTANCE],
        "the per-area turf rows are gone (#2772: the turf around Link is system/graphics')"
    );
    for s in m.settings.iter() {
        assert_eq!(s.store, Store::Options, "{}", s.key);
        assert!(s.native.abi.is_empty(), "{}: the renderer reads none of them now", s.key);
    }
}

#[test]
fn the_setting_scales_the_words_where_the_foliage_view_hits_its_site() {
    use api::ModId;
    use api::disk::MemDisk;
    use api::manifest::{Reader, file, parse};
    use api::perms::Grants;
    use api::services::Services;
    use api::services::host::{Hosts, ProgramHook, ProgramHookKind, ProgramSink};
    use api::settings::SettingValue;
    use game_sites::{MainThread, SiteId, chain};
    use host_sys::fake;
    use std::sync::Mutex;

    #[derive(Default)]
    struct Hooks(Mutex<Vec<ProgramHookKind>>);
    impl ProgramSink for Hooks {
        fn publish(&self, hooks: &[ProgramHook]) {
            *self.0.lock().unwrap() = hooks.iter().map(|h| h.kind.clone()).collect();
        }
        fn seen(&self, _: u64) -> Option<u64> {
            None
        }
    }

    struct Quiet;
    impl api::script::ScriptHost for Quiet {
        fn start(
            &mut self,
            _: &MainThread,
            _: &mut Services,
            _: &api::script::ScriptMod,
        ) -> Result<(), api::script::StartError> {
            Ok(())
        }
        fn frame_begin(&mut self, _: &MainThread, _: u64) {}
        fn fire(&mut self, _: &MainThread, _: &mut Services, _: u16, _: &api::value::Value, _: Option<&ModId>) {}
        fn settle(&mut self, _: &MainThread, _: &mut Services) {}
        fn frame_end(&mut self, _: &MainThread) {}
        fn stop(&mut self, _: &MainThread, _: &ModId, _: &str) {}
        fn reap(&mut self, _: &MainThread) -> Vec<(ModId, api::script::Stop)> {
            Vec::new()
        }
        fn listened(&self, _: u16) -> bool {
            false
        }
    }

    // (the foliage view's hit as the lifted code makes it: its stack, the three words the game stored there, then the
    // hook; what the GPU then reads is the copy of these words, which the game makes after the hook)
    let site = SiteId::by_name("foliage.grassReach").expect("the foliage view's site, in the site tables");
    let sp = 0x9310_0000;
    let (radius, fades) = (0x204, [0x190, 0x194]);
    let game = [22.0_f32, 0.002_634_86, 0.001_442_08];
    let hit = || {
        for (o, v) in [radius, fades[0], fades[1]].into_iter().zip(game) {
            assert!(game_core::mem::write(sp, o, v));
        }
        let mut raw = host_sys::Ctx::zeroed();
        raw.x[31] = sp;
        chain::fake_hit(site, &mut raw);
        [radius, fades[0], fades[1]].map(|o| game_core::mem::read::<f32>(sp, o).expect("mapped"))
    };
    fake::reset();
    fake::map(sp, 0x400);

    let main = MainThread::for_tests();
    let mut services = Services::for_tests(std::sync::Arc::new(MemDisk::new()));
    let hooks = Arc::new(Hooks::default());
    services.set_hosts(Hosts { programs: Some(hooks.clone()), ..Hosts::default() });
    let json = file::to_value(include_bytes!("../mod.toml")).expect("mod.toml").to_string();
    let manifest = std::sync::Arc::new(parse(json.as_bytes(), Reader::System).expect("its manifest"));
    let id = ModId::new(ID);
    let grants = Grants::from_names(["hooks.unsafe", "gfx.constants"]);
    services.mod_starting(&main, &id, &manifest, &grants, true);
    services.set_native(&id, Box::leak(Box::new(super::manifest())));
    let mut grass = Grass::default();
    {
        let mut cx = services.cx(&main, &id, grants.clone());
        grass.start(&mut cx).expect("it starts");
        cx.settings().set(GRASS_DISTANCE, &SettingValue::Int(3)).expect("4x");
        grass.setting_changed(&mut cx, GRASS_DISTANCE);
    }
    let [r, a, b] = hit();
    assert_eq!(r, 88.0, "4x: the radius four times as large");
    assert!((a * 4.0 - game[1]).abs() < 1e-9 && (b * 4.0 - game[2]).abs() < 1e-9, "4x: both fades four times as far");
    assert_eq!(hit(), [88.0, a, b], "each hit scales the words the game stored for it, once");
    {
        let mut cx = services.cx(&main, &id, grants.clone());
        cx.settings().set(GRASS_DISTANCE, &SettingValue::Int(0)).expect("Game's");
        grass.setting_changed(&mut cx, GRASS_DISTANCE);
    }
    assert_eq!(hit(), game, "Game's: the game's words");
    services.frame(&main, game_sites::Phase::Acquire, 1, 1.0 / 144.0, &mut Quiet);
    assert_eq!(
        *hooks.0.lock().unwrap(),
        [ProgramHookKind::Constant {
            program: 0x7650_519f_88e5_9b19,
            buffer: 3,
            word: 42,
            factor: 1.0 - 0.866,
            power: 0
        }],
        "only the flower update needs a minimum blend, even at the original grass distance"
    );
    {
        let mut cx = services.cx(&main, &id, grants.clone());
        cx.settings().set(GRASS_DISTANCE, &SettingValue::Int(1)).expect("2x");
        grass.setting_changed(&mut cx, GRASS_DISTANCE);
        grass.stop(&mut cx);
    }
    services.mod_stopped(&main, &id);
    services.frame(&main, game_sites::Phase::Acquire, 2, 1.0 / 144.0, &mut Quiet);
    assert!(hooks.0.lock().unwrap().is_empty());
    assert_eq!(hit(), game, "stopped: its handler is off the site");
}
