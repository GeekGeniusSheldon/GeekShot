//! The functions of a mod's code module whose address its code makes with an ADRP and an ADD far apart, on a made-up
//! image (the instructions assembled by clang; nothing from the game): a module with no unwind table, no symbol and no
//! relocation, so such an address is all that says a function is there. Missed, it has no lifted code, and the game
//! stops at the first call through the pointer.

#![allow(clippy::single_range_in_vec_init)] // (one run each: a list of ranges, as a function has them)

use cfg::plan::Plan;
use image::{Image, Module, Segment};
use std::ops::Range;

/// Where main is, and the module after it.
const MAIN: u64 = 0x8000_0000;
const MOD: u64 = 0x8001_0000;
/// The module's MOD0 header, its dynamic section, and the switch's table (its `.rodata`).
const MOD0: u64 = MOD + 0x2000;
const CASES: u64 = MOD + 0x2180;

const NOP: u32 = 0xd503_201f;
const RET: u32 = 0xd65f_03c0;

/// The module's code, each part at its offset:
/// ```text
/// 0010 init:   adrp x9, table
/// 0014         add  x9, x9, :lo12:table
/// 0018         adrp x0, near
/// 001c         add  x0, x0, :lo12:near       ; the pair together
/// 0020         adrp x1, far
/// 0024         adrp x2, far2
/// 0028         ldr  x3, [x9, #64]
/// 002c         ldr  x4, [x9, #72]
/// 0030         str  x3, [x9, #80]
/// 0034         str  x4, [x9, #88]
/// 0038         add  x1, x1, :lo12:far        ; six after its ADRP
/// 003c         add  x2, x2, :lo12:far2
/// 0040         adrp x21, hoisted
/// 0044         adrp x5, lost
/// 0048         adrp x6, stale
/// 004c         mov  x6, #0                   ; the page gone
/// 0050         bl   helper                   ; x5 is the callee's to change, x21 is not
/// 0054         cbz  w0, 005c
/// 0058         b    0060
/// 005c         ret
/// 0060         add  x7, x21, :lo12:hoisted   ; past a call and a branch
/// 0064         add  x5, x5, :lo12:lost
/// 0068         add  x6, x6, :lo12:stale
/// 006c         adrp x22, shared
/// 0070         nop (four)
/// 0080         add  x8, x22, :lo12:shared
/// 0084         bl   switch
/// 0088         ret
/// 0090 helper: ret
/// 00a0 near:   cbz  w0, shared
/// 00a4         ret
/// 00b0 shared: mov  w0, #1                   ; near branches here too
/// 00b4         ret
/// 00c0 switch: adrp x3, case0
/// 00c4         cmp  w0, #2
/// 00c8         b.hi 00fc
/// 00cc         adrp x1, cases
/// 00d0         add  x1, x1, :lo12:cases
/// 00d4         ldrb w2, [x1, w0, uxtw]
/// 00d8         add  x3, x3, :lo12:case0      ; six after its ADRP: the cases' base, no function
/// 00dc         add  x3, x3, x2, lsl #2
/// 00e0         br   x3
/// 00e4 case0:  mov  w0, #1
/// 00e8         ret
/// 00ec         mov  w0, #2
/// 00f0         ret
/// 00f4         mov  w0, #3
/// 00f8         ret
/// 00fc         ret
/// 1000 far, 1010 far2, 1020 hoisted, 1030 lost, 1040 stale: mov w0, #n; ret
/// ```
const CODE: &[(u64, &[u32])] = &[
    (0x0000, &[0x1400_0004]), // b init
    (0x0010, &[0xd000_0009, 0x9104_0129, 0x9000_0000, 0x9102_8000, 0xb000_0001, 0xb000_0002, 0xf940_2123]),
    (0x002c, &[0xf940_2524, 0xf900_2923, 0xf900_2d24, 0x9100_0021, 0x9100_4042, 0xb000_0015, 0xb000_0005]),
    (0x0048, &[0xb000_0006, 0xd280_0006, 0x9400_0010, 0x3400_0040, 0x1400_0002, RET]),
    (0x0060, &[0x9100_82a7, 0x9100_c0a5, 0x9101_00c6, 0x9000_0016, NOP, NOP, NOP, NOP, 0x9102_c2c8, 0x9400_000f, RET]),
    (0x0090, &[RET]),
    (0x00a0, &[0x3400_0080, RET]),
    (0x00b0, &[0x5280_0020, RET]),
    (0x00c0, &[0x9000_0003, 0x7100_081f, 0x5400_01a8, 0xd000_0001, 0x9106_0021, 0x3860_4822, 0x9103_9063]),
    (0x00dc, &[0x8b02_0863, 0xd61f_0060, 0x5280_0020, RET, 0x5280_0040, RET, 0x5280_0060, RET, RET]),
    (0x1000, &[0x5280_0040, RET]),
    (0x1010, &[0x5280_0060, RET]),
    (0x1020, &[0x5280_0080, RET]),
    (0x1030, &[0x5280_00a0, RET]),
    (0x1040, &[0x5280_00c0, RET]),
];

const NEAR: u64 = MOD + 0xa0;
const SHARED: u64 = MOD + 0xb0;
const SWITCH: u64 = MOD + 0xc0;
const CASE0: u64 = MOD + 0xe4;
const FAR: u64 = MOD + 0x1000;
const FAR2: u64 = MOD + 0x1010;
const HOISTED: u64 = MOD + 0x1020;
const LOST: u64 = MOD + 0x1030;
const STALE: u64 = MOD + 0x1040;

/// The plan of an image of main (one function, in its unwind table) and the module above, loaded under `name`.
fn plan(name: &str) -> Plan {
    plan_with(name, None)
}

/// [`plan`], the module with an unwind table that has this one function (offsets in it).
fn plan_with(name: &str, unwind: Option<Range<u64>>) -> Plan {
    let mut mem = vec![0u8; 0x1_4000];
    let mut put = |at: u64, words: &[u32]| {
        for (i, w) in words.iter().enumerate() {
            let at = (at - MAIN) as usize + 4 * i;
            mem[at..at + 4].copy_from_slice(&w.to_le_bytes());
        }
    };
    let mod0 = u32::from_le_bytes(*b"MOD0");
    // main: `ret` at 0x10, its MOD0 at 0x1000 (the dynamic section, empty, at 0x1040), its .eh_frame_hdr at 0x1080
    // with that one function, its FDE at 0x10c0
    put(MAIN, &[RET, 0x1000, NOP, NOP, RET]);
    put(MAIN + 0x1000, &[mod0, 0x40, 0, 0, 0x80, 0x94, 0]);
    put(MAIN + 0x1080, &[0x3B03_1B01, 0, 1, 0x10u32.wrapping_sub(0x1080), 0x40]);
    put(MAIN + 0x10c0, &[12, 1, 0x10u32.wrapping_sub(0x10c8), 4]);
    // the module: its code, its MOD0 (no unwind table), its dynamic section at 0x2040 (DT_INIT alone), the cases
    for &(at, words) in CODE {
        put(MOD + at, words);
    }
    put(MOD + 4, &[0x2000]);
    put(MOD0, &[mod0, 0x40]);
    put(MOD0 + 0x40, &[12, 0, 0x10, 0]);
    put(CASES, &[u32::from_le_bytes([0, 2, 4, 0xff])]);
    if let Some(f) = unwind {
        // (as main's: the .eh_frame_hdr at 0x2080, the FDE at 0x20c0)
        let (start, size) = (f.start as u32, (f.end - f.start) as u32);
        put(MOD0, &[mod0, 0x40, 0, 0, 0x80, 0x94, 0]);
        put(MOD0 + 0x80, &[0x3B03_1B01, 0, 1, start.wrapping_sub(0x2080), 0x40]);
        put(MOD0 + 0xc0, &[12, 1, start.wrapping_sub(0x20c8), size]);
    }
    let module = |name: &str, base: u64, size: u64, text: u64| Module {
        name: name.into(),
        base,
        size,
        build_id: String::new(),
        segments: vec![
            Segment { name: ".text".into(), addr: base, size: text },
            Segment { name: ".rodata".into(), addr: base + text, size: 0x1000 },
        ],
    };
    let modules = vec![module("main", MAIN, 0x1_0000, 0x1000), module(name, MOD, 0x4000, 0x2000)];
    let image = Image::new(MAIN, mem, modules).unwrap();
    cfg::discover(&image, cfg::entries::inputs(&image).unwrap())
}

fn runs(p: &Plan, entry: u64) -> Vec<Range<u64>> {
    p.functions.get(&entry).map(|f| f.runs.clone()).unwrap_or_default()
}

#[test]
fn a_mod_s_function_whose_address_is_made_far_apart_is_translated() {
    let p = plan("mod0.subsdk9");
    assert!(p.functions.contains_key(&NEAR), "the pair together");
    for (at, what) in [(FAR, "six instructions apart"), (FAR2, "two pairs interleaved"), (HOISTED, "past a call")] {
        assert!(p.entries.contains(&at), "{what}: no entry");
        assert_eq!(runs(&p, at), [at..at + 8], "{what}");
    }
}

#[test]
fn a_mod_s_function_another_one_branches_to_is_one_of_its_own_when_its_address_is_taken() {
    let p = plan("mod0.subsdk9");
    assert_eq!(runs(&p, SHARED), [SHARED..SHARED + 8]);
    assert_eq!(runs(&p, NEAR), [NEAR..NEAR + 8], "near still holds shared's code");
}

#[test]
fn an_address_whose_register_is_written_or_lost_before_the_add_is_none() {
    let p = plan("mod0.subsdk9");
    assert!(!p.entries.contains(&STALE), "the register was written again");
    assert!(!p.entries.contains(&LOST), "a call may have changed the register");
}

/// (the first case is an entry, as where the pair is together: the switch jumps to it as to a function)
#[test]
fn a_switch_whose_cases_address_is_made_far_apart_keeps_its_table() {
    let p = plan("mod0.subsdk9");
    assert_eq!(p.jump_tables[&(SWITCH + 0x20)], [CASE0, CASE0 + 8, CASE0 + 16]);
    for case in [CASE0, CASE0 + 8, CASE0 + 16] {
        assert!(p.functions.values().any(|f| f.contains(case)), "{case:#x}: a case with no code");
    }
}

/// (the module with an unwind table: one function from far to far2's end)
#[test]
fn an_address_inside_a_function_the_unwind_table_covers_is_none() {
    let p = plan_with("mod0.subsdk9", Some(FAR - MOD..FAR2 + 8 - MOD));
    assert!(p.entries.contains(&FAR), "the function's own start");
    assert!(!p.entries.contains(&FAR2), "a label inside it");
    assert!(p.entries.contains(&HOISTED), "a function outside it");
}

#[test]
fn an_address_of_data_is_no_entry() {
    let p = plan("mod0.subsdk9");
    assert!(p.entries.iter().all(|e| !(MOD0..MOD + 0x4000).contains(e)));
}

#[test]
fn the_game_s_own_modules_are_read_as_before() {
    let p = plan("subsdk0");
    assert!(p.entries.contains(&NEAR));
    for at in [FAR, FAR2, HOISTED, SHARED, LOST, STALE, CASE0] {
        assert!(!p.entries.contains(&at), "{at:#x}: an entry in the game's own module");
    }
    assert_eq!(runs(&p, NEAR), [NEAR..NEAR + 8, SHARED..SHARED + 8]);
}
