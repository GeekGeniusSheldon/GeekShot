//! Discovery on a made-up image (the instructions assembled by llvm-mc; nothing from the game): a function with a
//! bounded jump table, a call to a function named `setjmp`, and a PLT stub through a GOT slot.

use cfg::{Discovery, Inputs};
use image::{Image, Module, Segment};
use std::collections::{BTreeMap, BTreeSet, HashMap};

const BASE: u64 = 0x1000;
const RET: u32 = 0xd65f_03c0;

/// The program, at BASE:
/// ```text
/// 1000 cmp w0, #2              ; the bound: x0 indexes 3 entries
/// 1004 b.hi 1030
/// 1008 adrp x1, 1000
/// 100c add x1, x1, #0x100     ; the table at 1100
/// 1010 ldrb w2, [x1, w0, uxtw]
/// 1014 adr x3, 1020           ; the targets' base
/// 1018 add x3, x3, x2, lsl #2
/// 101c br x3
/// 1020 ret                    ; case 0
/// 1024 b 1030                 ; case 1
/// 1028 bl 1040                ; case 2: calls setjmp
/// 102c ret
/// 1030 ret                    ; the default
/// 1040 ret                    ; setjmp
/// 1050 adrp x16, 1000         ; a PLT stub: x17 from the GOT slot at 1108 (which holds 1040)
/// 1054 ldr x17, [x16, #0x108]
/// 1058 add x16, x16, #0x108
/// 105c br x17
/// ```
fn program() -> Image {
    program_with(0, 0)
}

/// The program with the word at `pc` replaced by `word` (pc 0: none replaced).
fn program_with(pc: u64, word: u32) -> Image {
    program_with_words(&[(pc, word)])
}

/// The program with each (pc, word) of `changes` in place of its word.
fn program_with_words(changes: &[(u64, u32)]) -> Image {
    program_with_all(changes, [0, 1, 2], None)
}

/// As [`program_with_words`], with a second module of this name over the image's last bytes.
fn program_with_module(changes: &[(u64, u32)], second: Option<&str>) -> Image {
    program_with_all(changes, [0, 1, 2], second)
}

/// The program with each (pc, word) of `changes` in place of its word, and these entries in its table.
fn program_with_table(changes: &[(u64, u32)], table: [u8; 3]) -> Image {
    program_with_all(changes, table, None)
}

/// The program with those words changed, these entries in its table, and a second module of this name if any.
fn program_with_all(changes: &[(u64, u32)], table: [u8; 3], second: Option<&str>) -> Image {
    let mut words: [(u64, u32); 18] = [
        (0x1000, 0x7100_081f),
        (0x1004, 0x5400_0168),
        (0x1008, 0x9000_0001),
        (0x100c, 0x9104_0021),
        (0x1010, 0x3860_4822),
        (0x1014, 0x1000_0063),
        (0x1018, 0x8b02_0863),
        (0x101c, 0xd61f_0060),
        (0x1020, 0xd65f_03c0),
        (0x1024, 0x1400_0003),
        (0x1028, 0x9400_0006),
        (0x102c, 0xd65f_03c0),
        (0x1030, 0xd65f_03c0),
        (0x1040, 0xd65f_03c0),
        (0x1050, 0x9000_0010),
        (0x1054, 0xf940_8611),
        (0x1058, 0x9104_2210),
        (0x105c, 0xd61f_0220),
    ];
    for &(pc, word) in changes {
        if let Some(slot) = words.iter_mut().find(|(at, _)| *at == pc) {
            slot.1 = word;
        }
    }
    let mut mem = vec![0u8; 0x200];
    for (pc, w) in words {
        let at = (pc - BASE) as usize;
        mem[at..at + 4].copy_from_slice(&w.to_le_bytes());
    }
    mem[0x100..0x103].copy_from_slice(&table); // the table's entries (words from 1020)
    mem[0x108..0x110].copy_from_slice(&0x1040u64.to_le_bytes()); // the GOT slot
    let main = if second.is_some() { 0x1f0 } else { 0x200 };
    let module = Module {
        name: "main".into(),
        base: BASE,
        size: main,
        build_id: String::new(),
        segments: vec![
            Segment { name: ".text".into(), addr: 0x1000, size: 0x100 },
            Segment { name: ".rodata".into(), addr: 0x1100, size: main - 0x100 },
        ],
    };
    let second = second.map(|name| Module {
        name: name.into(),
        base: BASE + main,
        size: 0x200 - main,
        build_id: String::new(),
        segments: vec![Segment { name: ".rodata".into(), addr: BASE + main, size: 0x200 - main }],
    });
    Image::new(BASE, mem, std::iter::once(module).chain(second).collect()).unwrap()
}

fn inputs() -> Inputs {
    Inputs {
        entries: BTreeSet::from([0x1000, 0x1040, 0x1050]),
        hooks: BTreeMap::new(),
        eh_starts: vec![0x1000, 0x1040, 0x1050],
        names: HashMap::from([(0x1040, "setjmp".to_string())]),
    }
}

#[test]
fn finds_the_table_the_stub_and_the_setjmp_owner() {
    let img = program();
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());

    assert_eq!(p.jump_tables[&0x101c], vec![0x1020, 0x1024, 0x1028]);
    let f = &p.functions[&0x1000];
    assert_eq!(f.runs, vec![0x1000..0x1034]);
    assert_eq!(f.labels, BTreeSet::from([0x1020, 0x1024, 0x1028, 0x1030]));
    assert_eq!(p.functions[&0x1040].runs, vec![0x1040..0x1044]);

    assert_eq!(p.plt[&0x1050], cfg::plan::Plt { target: 0x1040, slot: 0x1108 });

    // the call of setjmp makes its return address an entry, walked as a function of its own
    assert_eq!(p.setjmp_owners[&0x1000], vec![0x102c]);
    assert!(p.entries.contains(&0x102c));
    assert_eq!(p.functions[&0x102c].runs, vec![0x102c..0x1030]);
    assert_eq!(d.stats.counts.get("jt_bounded"), Some(&1));
}

#[test]
fn a_stub_that_leaves_x16_elsewhere_than_its_slot_is_no_plt_stub() {
    // `add x16, x16, #0x110` in place of #0x108: called, or with a mod's module only branched into (1030: b 1050),
    // its own instructions are lifted, not a stub that leaves the slot's address in x16
    for (word, stub) in [(0x9104_2210, true), (0x9104_4210, false)] {
        let img = program_with(0x1058, word);
        let mut d = Discovery::new(&img, inputs());
        d.run();
        assert_eq!(d.plan("image.bin".as_ref()).plt.contains_key(&0x1050), stub, "{word:x}, called");

        let img = program_with_module(&[(0x1058, word), (0x1030, 0x1400_0008)], Some("mod0.subsdk9"));
        let mut inp = inputs();
        inp.entries.remove(&0x1050);
        let mut d = Discovery::new(&img, inp);
        d.run();
        let p = d.plan("image.bin".as_ref());
        assert_eq!((p.plt.contains_key(&0x1050), p.entries.contains(&0x1050)), (stub, stub), "{word:x}");
        assert_eq!(p.functions[&0x1000].contains(0x1050), !stub, "{word:x}: a part of what branches there");
    }
}

#[test]
fn an_entry_inside_cuts_the_walk() {
    // 1030 an entry of its own: the function stops before it, and branches to it are no labels
    let img = program();
    let mut inp = inputs();
    inp.entries.insert(0x1030);
    let mut d = Discovery::new(&img, inp);
    d.run();
    let p = d.plan("image.bin".as_ref());
    let f = &p.functions[&0x1000];
    assert_eq!(f.runs, vec![0x1000..0x1030]);
    assert!(!f.labels.contains(&0x1030));
    assert_eq!(p.functions[&0x1030].runs, vec![0x1030..0x1034]);
}

#[test]
fn an_unbounded_table_reads_until_a_target_leaves_the_function() {
    // Without the compare (a NOP in its place) there is no bound: the table is read until an entry's target leaves
    // the function. Its bytes are 0, 1, 2, then five 0s (1020 five times more: kept, repeats and all, as the kit keeps
    // them within one table), then the GOT slot's 0x40 (1120: past the code), where it stops.
    let img = program_with(0x1000, 0xd503_201f);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    let mut expected = vec![0x1020, 0x1024, 0x1028];
    expected.extend([0x1020; 5]);
    assert_eq!(p.jump_tables[&0x101c], expected);
    assert_eq!(d.stats.counts.get("jt_unbounded"), Some(&1));
}

#[test]
fn an_index_masked_to_two_bits_bounds_its_table_at_four() {
    // `and w0, w0, #3` in the compare's place: no compare bounds the index, but what made it does, so four entries are
    // read (0, 1, 2 and the first of the five 0s), not until a target leaves the function
    let img = program_with(0x1000, 0x1200_0400);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], vec![0x1020, 0x1024, 0x1028, 0x1020]);
    assert_eq!(d.stats.counts.get("jt_bounded"), Some(&1));
}

/// The table read with no bound: until an entry leaves the code (the GOT slot's first byte, 0x40, at the eighth)
const UNBOUNDED: [u64; 8] = [0x1020, 0x1024, 0x1028, 0x1020, 0x1020, 0x1020, 0x1020, 0x1020];

#[test]
fn a_mask_the_table_s_block_can_be_reached_without_bounds_nothing() {
    // `cbnz w1, 1008; and w0, w0, #1` in the compare's place: the load's block is reached from the CBNZ too, with w0
    // unmasked, so the AND bounds nothing (not 2 entries)
    let img = program_with_words(&[(0x1000, 0x3500_0041), (0x1004, 0x1200_0000)]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], UNBOUNDED);
}

#[test]
fn a_mask_every_way_into_the_table_s_block_comes_through_bounds_it() {
    // `and w0, w0, #3; cbz w1, 1008`, the load's block reached two ways (the CBZ and its fall-through), both from the
    // AND: four entries
    let img = program_with_words(&[
        (0x1000, 0x1200_0400),
        (0x1004, 0x3400_0021),
        (0x1008, 0x9000_0001),
        (0x100c, 0x9104_0021),
        (0x1010, 0x3860_4822),
        (0x1014, 0x1000_0063),
        (0x1018, 0x8b02_0863),
    ]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], vec![0x1020, 0x1024, 0x1028, 0x1020]);
}

#[test]
fn a_mask_after_the_table_s_load_bounds_nothing() {
    // `ldrb w2, [x1, w0, uxtw]; adr x3, 1020; and w0, w5, #3; add x3, x3, x2, lsl #2; nop; br x3`: w0 is masked after
    // the load used it, so the AND says nothing of the index (not 4 entries)
    let img = program_with_words(&[
        (0x1000, 0x9000_0001),
        (0x1004, 0x9104_0021),
        (0x1008, 0x3860_4822),
        (0x100c, 0x1000_00a3),
        (0x1010, 0x1200_04a0),
        (0x1014, 0x8b02_0863),
        (0x1018, 0xd503_201f),
    ]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], UNBOUNDED);
}

#[test]
fn a_compare_of_another_register_does_not_cut_a_masked_table_short() {
    // `cmp w5, #1; b.hi 1030` (a range check of w5: 2) then `and w0, w0, #3; adr x1, 1100`: the index is masked to
    // four entries, the window's last compare says two of another register; the larger is read (not cases 2 and 3 left
    // to the switch's default, an indirect jump to no function)
    let img = program_with_words(&[(0x1000, 0x7100_04bf), (0x1008, 0x1200_0400), (0x100c, 0x1000_07a1)]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], vec![0x1020, 0x1024, 0x1028, 0x1020]);
    assert_eq!(d.stats.counts.get("jt_bounded"), Some(&1));
}

#[test]
fn a_compare_of_another_register_bounds_nothing() {
    // `cmp w5, #1; b.hi 1030`: two of w5, and nothing said of w0, which indexes the table
    let img = program_with(0x1000, 0x7100_04bf);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], UNBOUNDED);
}

#[test]
fn a_branch_on_a_later_compare_s_flags_bounds_nothing() {
    // `cmp w0, #1; cmp w5, w6; b.hi 1030; adr x1, 1100`: the B.HI is of w5 and w6
    let img = program_with_words(&[
        (0x1000, 0x7100_041f),
        (0x1004, 0x6b06_00bf),
        (0x1008, 0x5400_0148),
        (0x100c, 0x1000_07a1),
    ]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], UNBOUNDED);
}

#[test]
fn a_range_check_a_way_in_goes_round_bounds_nothing() {
    // `cbz w5, 100c; cmp w0, #1; b.hi 1030; 100c: adr x1, 1100`: from the CBZ, w0 is not checked
    let img = program_with_words(&[
        (0x1000, 0x3400_0065),
        (0x1004, 0x7100_041f),
        (0x1008, 0x5400_0148),
        (0x100c, 0x1000_07a1),
    ]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], UNBOUNDED);
}

#[test]
fn a_range_check_bounds_a_copy_made_before_it() {
    // `mov w4, w0; cmp w0, #2; b.hi 1030; adr x1, 1100; ldrb w2, [x1, w4, uxtw]`
    let img = program_with_words(&[
        (0x1000, 0x2a00_03e4),
        (0x1004, 0x7100_081f),
        (0x1008, 0x5400_0148),
        (0x100c, 0x1000_07a1),
        (0x1010, 0x3864_4822),
    ]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], vec![0x1020, 0x1024, 0x1028]);
    assert_eq!(d.stats.counts.get("jt_bounded"), Some(&1));
}

/// An image of `size` bytes of code at 0x1000, `words` in it (the rest traps), its data after it: `data`'s bytes, by
/// address.
fn program_of(size: u64, words: &[(u64, u32)], data: &[(u64, &[u8])]) -> Image {
    let mut mem = vec![0u8; size as usize + 0x100];
    for &(pc, w) in words {
        let at = (pc - BASE) as usize;
        mem[at..at + 4].copy_from_slice(&w.to_le_bytes());
    }
    for &(to, bytes) in data {
        let at = (to - BASE) as usize;
        mem[at..at + bytes.len()].copy_from_slice(bytes);
    }
    let segment = |name: &str, addr, size| Segment { name: name.into(), addr, size };
    let module = Module {
        name: "main".into(),
        base: BASE,
        size: size + 0x100,
        build_id: String::new(),
        segments: vec![segment(".text", BASE, size), segment(".rodata", BASE + size, 0x100)],
    };
    Image::new(BASE, mem, vec![module]).unwrap()
}

/// The tables found in `img` from the entry 0x1000, with these unwind starts.
fn tables(img: &Image, eh_starts: &[u64]) -> BTreeMap<u64, Vec<u64>> {
    let entries = BTreeSet::from([0x1000]);
    let mut d = Discovery::new(img, Inputs { entries, eh_starts: eh_starts.to_vec(), ..Inputs::default() });
    d.run();
    d.plan("image.bin".as_ref()).jump_tables
}

/// `ldrb w2, [x1, w0, uxtw]; adr x3, <pc + 16>; add x3, x3, x2, lsl #2; br x3` at `pc`.
fn dispatch(pc: u64) -> [(u64, u32); 4] {
    [(pc, 0x3860_4822), (pc + 4, 0x1000_0063), (pc + 8, 0x8b02_0863), (pc + 12, 0xd61f_0060)]
}

/// Two switches, the second a way into the first past its range check, and walked after it.
fn two_switches() -> Vec<(u64, u32)> {
    // `cbz w5, 1040; adr x1, 1200; cmp w0, #1; b.hi 103c; b 1020`, the switch at 1020 (its table 0, 1, 2, then what
    // leaves the code). At 1040, walked after it: `mov w0, #2; adr x1, 1200; and w4, w4, #1; adr x6, 1210;
    // ldrb w7, [x6, w4, uxtw]; adr x8, 1020; add x8, x8, x7, lsl #2; br x8`, a switch whose cases are 1020 (with the
    // two of w0) and 1034
    let mut words = vec![
        (0x1000, 0x3400_0205),
        (0x1004, 0x1000_0fe1),
        (0x1008, 0x7100_041f),
        (0x100c, 0x5400_0188),
        (0x1010, 0x1400_0004),
        (0x1030, RET),
        (0x1034, RET),
        (0x1038, RET),
        (0x103c, RET),
        (0x1040, 0x5280_0040),
        (0x1044, 0x1000_0de1),
        (0x1048, 0x1200_0084),
        (0x104c, 0x1000_0e26),
        (0x1050, 0x3864_48c7),
        (0x1054, 0x10ff_fe68),
        (0x1058, 0x8b07_0908),
        (0x105c, 0xd61f_0100),
    ];
    words.extend(dispatch(0x1020));
    words
}

#[test]
fn a_switch_found_later_that_jumps_past_the_range_check_unbounds_the_table() {
    let img = program_of(0x200, &two_switches(), &[(0x1200, &[0, 1, 2, 0xff]), (0x1210, &[0, 5])]);
    let found = tables(&img, &[0x1000, 0x1200]);
    assert_eq!(found[&0x105c], [0x1020, 0x1034]);
    assert_eq!(found[&0x102c], [0x1030, 0x1034, 0x1038], "the case only the other switch chooses");
}

#[test]
fn a_case_that_jumps_back_past_the_index_s_bound_unbounds_its_own_table() {
    // `and w0, w0, #1; adr x1, 1200; cbz w5, 1020; 100c: ldrb w2, [x1, w0, uxtw]; mov w0, #2; adr x3, 1020;
    // add x3, x3, x2, lsl #2; br x3; 1020: b 100c`: the first case, which the CBZ goes to too (w0 masked), goes back to
    // the switch with the two of w0
    let words = [
        (0x1000, 0x1200_0000),
        (0x1004, 0x1000_0fe1),
        (0x1008, 0x3400_00c5),
        (0x100c, 0x3860_4822),
        (0x1010, 0x5280_0040),
        (0x1014, 0x1000_0063),
        (0x1018, 0x8b02_0863),
        (0x101c, 0xd61f_0060),
        (0x1020, 0x17ff_fffb),
        (0x1024, RET),
        (0x1028, RET),
    ];
    let img = program_of(0x200, &words, &[(0x1200, &[0, 1, 2, 0xff])]);
    assert_eq!(tables(&img, &[0x1000, 0x1200])[&0x101c], [0x1020, 0x1024, 0x1028]);
}

#[test]
fn a_jump_only_a_grown_table_reaches_may_have_no_table() {
    // the case only the other switch chooses, at 1038, is `add x9, x9, x10; br x9`: a jump no table is found for, met
    // for the first time once the first switch's table has grown
    let mut words = two_switches();
    words.extend([(0x100c, 0x5400_0128), (0x1038, 0x8b0a_0129), (0x103c, 0xd61f_0120)]);
    let img = program_of(0x200, &words, &[(0x1200, &[0, 1, 2, 0xff]), (0x1210, &[0, 5])]);
    let mut d = Discovery::new(
        &img,
        Inputs { entries: BTreeSet::from([0x1000]), eh_starts: vec![0x1000, 0x1200], ..Inputs::default() },
    );
    d.run();
    assert_eq!(d.plan("image.bin".as_ref()).jump_tables[&0x102c], [0x1030, 0x1034, 0x1038]);
    assert_eq!(d.stats.counts.get("jt_no_table"), Some(&1));
}

#[test]
fn a_table_a_later_function_finds_is_in_the_earlier_one_too() {
    // the function at 1000 is `mov x1, #0; b 1020`, to a switch whose table (x1) it does not have: missed there. The one
    // at 1040, walked after it, goes to that switch from its own, with x1 made, and finds it: `mov w0, #2;
    // adrp x1, 1000; add x1, x1, #200; and w4, w4, #1; adr x6, 1210; ldrb w7, [x6, w4, uxtw]; adr x8, 1020;
    // add x8, x8, x7, lsl #2; br x8`. (At 1064, reached by nothing, another table for x1: which one is not a guess)
    let mut words = vec![
        (0x1000, 0xd280_0001),
        (0x1004, 0x1400_0007),
        (0x1030, RET),
        (0x1034, RET),
        (0x1038, RET),
        (0x1040, 0x5280_0040),
        (0x1044, 0x9000_0001),
        (0x1048, 0x9108_0021),
        (0x104c, 0x1200_0084),
        (0x1050, 0x1000_0e06),
        (0x1054, 0x3864_48c7),
        (0x1058, 0x10ff_fe48),
        (0x105c, 0x8b07_0908),
        (0x1060, 0xd61f_0100),
        (0x1064, 0x9000_0001),
        (0x1068, 0x910c_0021),
        (0x106c, RET),
    ];
    words.extend(dispatch(0x1020));
    let img = program_of(0x200, &words, &[(0x1200, &[0, 1, 2, 0xff]), (0x1210, &[0, 5])]);
    let entries = BTreeSet::from([0x1000, 0x1040]);
    let mut d = Discovery::new(&img, Inputs { entries, eh_starts: vec![0x1000, 0x1200], ..Inputs::default() });
    d.run();
    assert_eq!(d.stats.counts.get("jt_second_pass"), Some(&1), "missed in the first walk");
    let plan = d.plan("image.bin".as_ref());
    assert_eq!(plan.jump_tables[&0x102c], [0x1030, 0x1034, 0x1038]);
    for entry in [0x1000, 0x1040] {
        assert!([0x1030, 0x1034, 0x1038].iter().all(|&t| plan.functions[&entry].contains(t)), "{entry:x}");
    }
}

#[test]
fn a_far_branch_past_the_range_check_unbounds_the_table() {
    // `cbz w5, 1010; cmp w0, #1; b.hi 1040; b 1020; 1010: b <far>`, the switch at 1020 (`adrp x1, <data>`, then its
    // load). Far away, past the code the search takes where no unwind table bounds it: `mov w0, #2; b 1020`, not
    // through the range check. And the same with the far code a function of its own in the unwind table
    const FAR: u64 = 0x1_4000;
    const DATA: u64 = 0x1_5000;
    let b = |from: u64, to: u64| 0x1400_0000 | ((to.wrapping_sub(from) >> 2) as u32 & 0x03ff_ffff);
    let mut words = vec![
        (0x1000, 0x3400_0085),
        (0x1004, 0x7100_041f),
        (0x1008, 0x5400_01c8),
        (0x100c, b(0x100c, 0x1020)),
        (0x1010, b(0x1010, FAR)),
        (0x1020, 0x9000_00a1),
        (0x1034, RET),
        (0x1038, RET),
        (0x103c, RET),
        (0x1040, RET),
        (FAR, 0x5280_0040),
        (FAR + 4, b(FAR + 4, 0x1020)),
    ];
    words.extend(dispatch(0x1024));
    let img = program_of(DATA - BASE, &words, &[(DATA, &[0, 1, 2])]);
    for starts in [&[0x1000][..], &[0x1000, FAR]] {
        let found = &tables(&img, starts)[&0x1030];
        assert!(found.contains(&0x103c), "the case only the far code chooses, unwind starts {starts:x?}: {found:x?}");
    }
}

#[test]
fn a_range_check_of_a_value_a_system_call_replaces_bounds_nothing() {
    // `cmp w0, #1; b.hi 1030; svc #0x10; adr x1, 1100`: w0 is the system call's answer, not what was checked
    let img = program_with_words(&[
        (0x1000, 0x7100_041f),
        (0x1004, 0x5400_0168),
        (0x1008, 0xd400_0201),
        (0x100c, 0x1000_07a1),
    ]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], UNBOUNDED);
    // `adr x1, 1100; mov w4, w0; svc #0x10; cmp w0, #1; b.hi 1030; ldrb w2, [x1, w4, uxtw]`: the answer is checked, and
    // the table indexed by what w0 was before
    let img = program_with_words(&[
        (0x1000, 0x1000_0801),
        (0x1004, 0x2a00_03e4),
        (0x1008, 0xd400_0201),
        (0x100c, 0x7100_041f),
        (0x1010, 0x5400_0108),
        (0x1014, 0x3864_4822),
        (0x1018, 0x1000_0063),
        (0x101c, 0x8b02_0863),
        (0x1020, 0xd61f_0060),
    ]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert!(p.jump_tables[&0x1020].len() > 2, "{:x?}", p.jump_tables);
}

#[test]
fn an_entry_at_the_function_s_end_does_not_end_the_table() {
    // the second entry is the function's end (1040), where clang points a value it knows the index never has: the third
    // is a case all the same
    let img = program_with_table(&[], [0, 8, 2]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], vec![0x1020, 0x1028]);
}

#[test]
fn an_entry_the_add_sign_extends_is_signed() {
    // GCC's: `adr x3, 1030; add x3, x3, w2, sxtb #2`, the cases before their base
    let img = program_with_table(&[(0x1014, 0x1000_00e3), (0x1018, 0x8b22_8863)], [0xfc, 0xfd, 0xfe]);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], vec![0x1020, 0x1024, 0x1028]);
}

#[test]
fn a_compare_s_shifted_immediate_bounds_by_its_value() {
    // `cmp w0, #1, lsl #12`: 4096 entries, past what a table is taken to hold, so no bound (read until an entry leaves
    // the function), not two
    let img = program_with(0x1000, 0x7140_041f);
    let mut d = Discovery::new(&img, inputs());
    d.run();
    let p = d.plan("image.bin".as_ref());
    assert_eq!(p.jump_tables[&0x101c], UNBOUNDED);
}
