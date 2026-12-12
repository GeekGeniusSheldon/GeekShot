//! Single features' sites as the supported build places them (game-free): the field of
//! view's lens, the follow camera's speed (#3618), the cloth kernels' sphere and capsule tail, and the sound gate's
//! held frame. The callbacks behind them are game-core's and cloth's tests.
use sites::{CodeSite, Form, Site, Tables, load};
use std::path::PathBuf;

const SUPPORTED: &str = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";

fn all() -> (Vec<Site>, sites::HostList, Vec<toml::Table>) {
    let tables = Tables::new(PathBuf::from(concat!(env!("CARGO_MANIFEST_DIR"), "/../../../game")));
    let host = tables.host().unwrap().unwrap();
    let sites = load(&tables, SUPPORTED, Some(&host)).unwrap().unwrap().sites;
    (sites, host, tables.owned_definitions().unwrap().into_iter().map(|(_, d)| d).collect())
}

fn code<'a>(sites: &'a [Site], name: &str, function: u64, form: Form) -> &'a CodeSite {
    let c = sites.iter().find(|s| s.name == name).and_then(|s| s.code()).unwrap_or_else(|| panic!("no site {name}"));
    assert_eq!((c.function, c.form), (function, form), "{name}");
    c
}

fn words(sig: &sites::Signature) -> Vec<(u32, u32)> {
    sig.words().iter().map(|w| (w.value, w.mask)).collect()
}

/// The word the guards hold at each offset.
fn guarded(c: &CodeSite) -> std::collections::BTreeMap<u64, (u32, u32)> {
    c.guards
        .iter()
        .flat_map(|g| words(&g.signature).into_iter().enumerate().map(move |(i, w)| (g.offset + 4 * i as u64, w)))
        .collect()
}

fn engine(defs: &[toml::Table], name: &str) -> Option<String> {
    let row = defs.iter().find(|d| d.get("name").and_then(|v| v.as_str()) == Some(name))?;
    row.get("engine").and_then(|v| v.as_str()).map(str::to_owned)
}

#[test]
fn the_lens_is_after_the_angle_s_load_with_a_slot_and_a_callback() {
    let (sites, host, defs) = all();
    let c = code(&sites, "camera.lens", 0x804e_48c0, Form::After);
    assert_eq!(c.offset, Some(0xa38));
    assert_eq!(c.signature_offset, 0xa38, "camera.lens's signature does not start at the angle's load");
    // (the angle load, the half-angle's multiply and the projection angle's store, whole words)
    let want = [0xbd41_3e60, 0x1e21_0808, 0xbd00_a280].map(|w| (w, u32::MAX));
    assert_eq!(words(c.signature.as_ref().unwrap()), want);
    assert_eq!(host.sites.get(&sites::ident("camera.lens")).map(String::as_str), Some("camera.lens"));
    assert!(engine(&defs, "camera.lens").is_some());
}

#[test]
fn the_follow_speed_is_between_the_square_root_and_the_divide() {
    let (sites, _, defs) = all();
    let s = sites.iter().find(|s| s.name == "camera.followSpeed").unwrap();
    let c = code(&sites, "camera.followSpeed", 0x8064_4c80, Form::After);
    assert_eq!(c.offset, Some(0x278c));
    assert_eq!(c.inside.as_deref(), Some("camera.update"));
    assert_eq!(
        s.args.iter().map(ToString::to_string).collect::<Vec<_>>(),
        ["s0:f32:distance", "s4:f32:param", "s10:f32:step"]
    );
    assert_eq!((s.shape, s.thread), (sites::Shape::Data, sites::Thread::Worker));
    let g = guarded(c);
    // (ldr s4, [x19, #0x1c0] before; fsqrt s0, s0 at the site; fdiv s0, s0, s4 after: each exact)
    for (at, w) in [(0x2788, 0xbd41_c264), (0x278c, 0x1e21_c000), (0x2790, 0x1e24_1800)] {
        assert_eq!(g.get(&at), Some(&(w, u32::MAX)), "camera.followSpeed's guard at {at:#x}");
    }
    assert_eq!(engine(&defs, "camera.followSpeed").as_deref(), Some("hos_site_camera_follow_speed"));
}

#[test]
fn the_cloth_sites_jump_to_their_ways_out_behind_their_guards() {
    let (sites, ..) = all();
    let sphere = code(&sites, "cloth.sphere", 0x81c1_a240, Form::Jump);
    let end = code(&sites, "cloth.sphereRecordsEnd", 0x81c1_a240, Form::Before);
    assert_eq!((sphere.offset, end.offset), (Some(0xe8), Some(0x560c)));
    assert_eq!(sphere.to, end.offset, "cloth.sphere does not jump to the batch loop's way out");
    // (a call with no particles left over never reaches cloth.capsuleTail: the ands / b.eq that skip the tail loop)
    let tail = code(&sites, "cloth.capsuleTail", 0x81b8_c000, Form::Jump);
    assert_eq!(tail.offset, Some(0x58d0));
    let g = guarded(tail);
    assert_eq!((g.get(&0x58bc), g.get(&0x58c0)), (Some(&(0x7200_0d29, u32::MAX)), Some(&(0x5400_0000, 0xff00_001f))));
}

const PHASE0: u64 = 0x8043_5860; // (phase 0's second half: the module loops, then the sound system's update)
const UPDATE: u64 = 0x8012_f9c0; // (the sound system's update, xlink's)

#[test]
fn a_held_sound_frame_takes_the_queued_commands_and_skips_the_rest() {
    // (#3308 skipped the whole update on a frame the 60 Hz gate held: commands waited, the Goron City idol's drag
    // sound stopped. On a held frame each gate jump is taken: what lies under one is skipped.)
    let (sites, ..) = all();
    let jumps: Vec<(&str, &CodeSite)> = sites
        .iter()
        .filter_map(|s| Some((s.name.as_str(), s.code()?)))
        .filter(|(n, c)| c.form == Form::Jump && [PHASE0, UPDATE].contains(&c.function) && n.starts_with("sound."))
        .filter(|(n, _)| !["sound.moduleUpdate", "sound.moduleUpdateLate"].contains(n))
        .collect();
    let skipped =
        |f: u64, at: u64| jumps.iter().any(|(_, c)| c.function == f && c.offset.unwrap() <= at && at < c.to.unwrap());
    let runs = |f: u64, at: u64| !(f == UPDATE && skipped(PHASE0, 0xc4)) && !skipped(f, at);
    for (what, f, at, held) in [
        ("phase 0's call of the update", PHASE0, 0xc4, true),
        ("the update's taking of the queued commands", UPDATE, 0x1e0, true),
        ("the update's flush", UPDATE, 0x21c, false),
        ("the engine's vt+16 call in the update", UPDATE, 0x250, false),
        ("the engine's vt+24 call in the update", UPDATE, 0x270, false),
        ("the load of the update's call count", UPDATE, 0x288, false),
        ("the epilogue's count add", UPDATE, 0x294, true),
        ("the epilogue's count store", UPDATE, 0x2a4, true),
        ("the engine's vt+24 call after the update", PHASE0, 0xf0, false),
        ("the third module loop's call", PHASE0, 0x118, false),
    ] {
        assert_eq!(runs(f, at), held, "on a held frame {what}");
    }
    for (n, c) in &jumps {
        assert!(c.to.unwrap() > c.offset.unwrap(), "{n} jumps back");
    }
    let by = |n: &str| jumps.iter().find(|(m, _)| *m == n).unwrap_or_else(|| panic!("no jump site {n}")).1;
    let phase0 = by("sound.systemUpdate");
    let call = ((0xc4 - phase0.signature_offset) / 4) as usize;
    assert_eq!(
        words(phase0.signature.as_ref().unwrap())[call],
        (0x97f3_e827, u32::MAX),
        "phase 0's call target, exact"
    );
    let held = by("sound.systemHeld");
    for (at, w) in [(0x294, 0x1100_0508), (0x2a4, 0xb909_9a68)] {
        assert!(
            held.guards.iter().any(|g| g.offset == at && words(&g.signature) == [(w, u32::MAX)]),
            "the held jump guards +{at:#x}"
        );
    }
}
