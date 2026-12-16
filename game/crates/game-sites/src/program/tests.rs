use super::*;
use host_sys::fake;
use site_table::rules::parse;

const ANIM: u64 = 0x9000_0000;
const WRAPPER: u64 = 0x9000_0100;

/// The text mod's rules, its rules.toml: what these tests hold them to is what its native handler did on the same
/// written hits (the parity test the native mod had before it was removed).
const TEXT_RULES: &str = include_str!("../../../../mods/text/rules.toml");

fn layout() -> Layout {
    Layout::parse([("speed", "f32"), ("size", "f32")]).unwrap()
}

/// The fake game's text pane at `anim` (each test its own addresses: the keep tables are the engine's, shared by
/// every test of the run).
fn setup_at(anim: u64) {
    let wrapper = anim + 0x100;
    fake::reset();
    fake::map(anim, 0x400);
    fake::write_u64(anim + 0x28, wrapper);
    fake::write_u64(wrapper + 0x08, anim + 0x300);
    fake::write_u32(wrapper + 0x28, 0.8f32.to_bits());
    fake::write_u32(wrapper + 0x38, 0.8f32.to_bits());
}

fn setup() {
    setup_at(ANIM);
}

fn f32_at(a: u64) -> f32 {
    let b = fake::read(a, 4);
    f32::from_le_bytes([b[0], b[1], b[2], b[3]])
}

fn program(owner: &str, text: &str, snap: Option<SnapshotId>) -> Result<Program, String> {
    let rules = parse(text)?;
    let site = SiteId::by_name(&rules[0].site).unwrap();
    let c = rules.iter().map(|r| compile(owner, r, &layout(), snap).map(Arc::new)).collect::<Result<Vec<_>, _>>()?;
    Program::new(site, c)
}

fn publish(id: SnapshotId, speed: f32, size: f32) {
    snapshot::publish(id, vec![u64::from(speed.to_bits()), u64::from(size.to_bits())].into_boxed_slice());
}

#[test]
fn the_text_rules_scale_the_step_and_keep_the_panes_size() {
    let _turn = crate::turn();
    setup();
    let id = snapshot::claim(2).unwrap();
    let p = program("system/text", TEXT_RULES, Some(id)).unwrap();
    assert!(p.rules.iter().all(|r| r.tier() == Tier::Unsafe), "the mod's own site, and fields");
    let mut raw = guest::Ctx::zeroed();
    raw.x[19] = ANIM;
    let mut g = GuestCtx::new(&mut raw);
    g.set_vreg_f32(0, 0.5);
    publish(id, 2.0, 1.25);
    p.apply(&mut g);
    assert_eq!(g.vreg_f32(0), 0.5, "no letters: nothing");
    assert_eq!(f32_at(WRAPPER + 0x28), 0.8);
    g.set_w(9, 12);
    p.apply(&mut g);
    assert_eq!(g.vreg_f32(0), 1.0, "2x");
    assert_eq!(f32_at(WRAPPER + 0x28), 0.8 * 1.25);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8 * 1.25);
    g.set_vreg_f32(0, 0.5);
    p.apply(&mut g);
    assert_eq!(f32_at(WRAPPER + 0x28), 0.8 * 1.25, "not scaled twice");
    fake::write_u32(WRAPPER + 0x28, 0.6f32.to_bits());
    p.apply(&mut g);
    assert_eq!(f32_at(WRAPPER + 0x28), 0.6 * 1.25, "the game wrote its own again");
    publish(id, 1.0, 1.0);
    g.set_vreg_f32(0, 0.5);
    p.apply(&mut g);
    assert_eq!(g.vreg_f32(0), 0.5, "Normal: the game's time");
    assert_eq!(f32_at(WRAPPER + 0x28), 0.6, "Original gives the game's back");
    publish(id, 1.0, 1.5);
    p.apply(&mut g);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8 * 1.5);
    for t in p.keep_tables() {
        t.restore();
    }
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8, "given back");
    assert_eq!(f32_at(WRAPPER + 0x28), 0.6);
    snapshot::release(id);
}

#[test]
fn a_kept_field_is_given_back_only_when_its_last_program_goes() {
    let _turn = crate::turn();
    const ANIM: u64 = 0x9300_0000;
    const WRAPPER: u64 = ANIM + 0x100;
    setup_at(ANIM);
    let id = snapshot::claim(2).unwrap();
    let old = program("system/text", TEXT_RULES, Some(id)).unwrap();
    publish(id, 1.0, 1.25);
    let mut raw = guest::Ctx::zeroed();
    raw.x[19] = ANIM;
    let mut g = GuestCtx::new(&mut raw);
    g.set_w(9, 12);
    old.apply(&mut g);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8 * 1.25);
    // (the rules published again: the new program holds the same tables, and the old one goes once no hit runs it)
    let new = program("system/text", TEXT_RULES, Some(id)).unwrap();
    drop(old);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8 * 1.25, "still kept: the new program holds its table");
    // (the rules taken away: a hit still running the last program scales the field once more before it goes)
    new.apply(&mut g);
    drop(new);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8, "given back once its last program went");
    assert_eq!(f32_at(WRAPPER + 0x28), 0.8);
    snapshot::release(id);
}

#[test]
fn a_kept_field_stays_with_a_program_that_took_its_table_before_the_last_one_let_go() {
    // (Program's Drop in two steps, its count let go and then its give-back, a new program between them: the give-back
    // Drop runs, `restore_unused`; `a_kept_field_is_given_back_only_when_its_last_program_goes` covers Drop whole)
    let _turn = crate::turn();
    const ANIM: u64 = 0x9340_0000;
    const WRAPPER: u64 = ANIM + 0x100;
    setup_at(ANIM);
    let id = snapshot::claim(2).unwrap();
    publish(id, 1.0, 1.25);
    let mut raw = guest::Ctx::zeroed();
    raw.x[19] = ANIM;
    let mut g = GuestCtx::new(&mut raw);
    g.set_w(9, 12);
    let mut old = program("system/text", TEXT_RULES, Some(id)).unwrap();
    old.apply(&mut g);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8 * 1.25);
    // (the old program's last reader gone, its count let go; a new program takes the table and hits before the old
    // one's give-back runs: the old one goes with its keep list taken out, so its Drop lets go of nothing)
    let tables: Vec<Arc<KeepTable>> = std::mem::take(&mut old.keeps).into_iter().map(|(_, t)| t).collect();
    for t in &tables {
        t.programs.fetch_sub(1, Ordering::AcqRel);
    }
    drop(old);
    let new = program("system/text", TEXT_RULES, Some(id)).unwrap();
    new.apply(&mut g);
    for t in &tables {
        t.restore_unused();
    }
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8 * 1.25, "the new program's: not given back under it");
    new.apply(&mut g);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8 * 1.25, "and not scaled twice after");
    drop(new);
    assert_eq!(f32_at(WRAPPER + 0x38), 0.8, "given back when the new one goes");
    snapshot::release(id);
}

#[test]
fn an_unaligned_kept_field_is_given_back() {
    let _turn = crate::turn();
    const CAMERA: u64 = 0x9380_0000;
    fake::reset();
    fake::map(CAMERA, 0x100);
    fake::write(CAMERA + 0x12, &0.5f32.to_le_bytes());
    let rules =
        parse("format = 1\n[[rule]]\nsite = \"camera.lens\"\nkeep = { fields = [\"camera+0x12:f32\"], by = 2 }\n")
            .unwrap();
    let p = Program::new(
        SiteId::by_name("camera.lens").unwrap(),
        vec![Arc::new(compile("a/b", &rules[0], &layout(), None).unwrap())],
    )
    .unwrap();
    let mut raw = guest::Ctx::zeroed();
    raw.x[19] = CAMERA;
    let mut g = GuestCtx::new(&mut raw);
    p.apply(&mut g);
    assert_eq!(f32_at(CAMERA + 0x12), 1.0, "kept at twice the game's");
    drop(p);
    assert_eq!(f32_at(CAMERA + 0x12), 0.5, "the game's back, read through its bytes");
}

#[test]
fn a_field_never_scaled_is_left_alone_at_a_factor_of_one() {
    let _turn = crate::turn();
    const ANIM: u64 = 0x9200_0000;
    const WRAPPER: u64 = ANIM + 0x100;
    setup_at(ANIM);
    let id = snapshot::claim(2).unwrap();
    let p = program("system/text", TEXT_RULES, Some(id)).unwrap();
    publish(id, 1.0, 1.0);
    let mut raw = guest::Ctx::zeroed();
    raw.x[19] = ANIM;
    raw.x[9] = 3;
    let mut g = GuestCtx::new(&mut raw);
    p.apply(&mut g);
    assert!(fake::marks().is_empty(), "nothing written");
    // (a pane not set up yet: its wrapper's pane pointer is 0)
    fake::write_u64(WRAPPER + 0x08, 0);
    publish(id, 1.0, 1.5);
    p.apply(&mut g);
    assert_eq!(f32_at(WRAPPER + 0x28), 0.8);
    snapshot::release(id);
}

#[test]
fn a_rule_is_checked_against_its_site_and_its_tier_is_what_it_reaches() {
    let _turn = crate::turn();
    let id = snapshot::claim(2).unwrap();
    let one = |owner: &str, body: &str| {
        let rules = parse(&format!("format = 1\n[[rule]]\n{body}\n")).unwrap();
        compile(owner, &rules[0], &layout(), Some(id))
    };
    let t = |owner: &str, body: &str| one(owner, body).map(|c| c.tier());
    assert_eq!(t("a/b", "site = \"camera.lens\"\nscale = \"angle\"\nby = \"snapshot.speed\""), Ok(Tier::Change));
    assert_eq!(
        t("a/b", "site = \"camera.lens\"\ncapture = { name = \"lens\", values = [\"angle\"] }"),
        Ok(Tier::Observe)
    );
    assert_eq!(t("a/b", "site = \"camera.lens\"\nset = \"camera\"\nby = 0"), Ok(Tier::Unsafe), "a pointer changed");
    assert_eq!(t("a/b", "site = \"camera.lens\"\nset = \"camera+0x10:f32\"\nby = 1.5"), Ok(Tier::Unsafe), "a field");
    assert!(one("a/b", "site = \"text.letterStep\"\nscale = \"time\"\nby = 2").unwrap_err().contains("system/text's"));
    assert!(one("a/b", "site = \"no.such\"\nset = \"x\"\nby = 1").unwrap_err().contains("no hook site"));
    assert!(one("a/b", "site = \"camera.lens\"\nset = \"nope\"\nby = 1").unwrap_err().contains("not one of"));
    assert!(one("a/b", "site = \"camera.lens\"\nor = \"angle\"\nby = 1").unwrap_err().contains("whole numbers"));
    assert!(one("a/b", "site = \"camera.lens\"\nscale = \"angle\"\nby = \"snapshot.nope\"").is_err());
    assert!(one("a/b", "site = \"camera.lens\"\nanswer = 1").unwrap_err().contains("does not take an answer"));
    assert!(
        one("a/b", "site = \"camera.lens\"\nkeep = { fields = [\"camera+0x10:u32\"], by = 2 }")
            .unwrap_err()
            .contains("f32")
    );
    let none =
        parse("format = 1\n[[rule]]\nsite = \"camera.lens\"\nscale = \"angle\"\nby = \"snapshot.speed\"\n").unwrap();
    assert!(compile("a/b", &none[0], &layout(), None).unwrap_err().contains("snapshot"));
    snapshot::release(id);
}

#[test]
fn captures_take_arguments_fields_and_bounded_text() {
    let _turn = crate::turn();
    fake::reset();
    fake::map(0x9100_0000, 0x1000);
    let name = "Kokiri Forest";
    let utf16: Vec<u8> = name.encode_utf16().flat_map(u16::to_le_bytes).chain([0, 0]).collect();
    fake::write(0x9100_0040, &utf16);
    fake::write_u32(0x9100_0010, 7);
    let rules = parse(
        "format = 1\n[[rule]]\nsite = \"camera.lens\"\ncapture = { name = \"lens\", kind = \"ring\", values = [\"angle\", \"camera+0x10:u32\"], text = { at = \"camera+0x20:ptr\", max = 6, utf16 = true } }\n",
    )
    .unwrap();
    fake::write_u64(0x9100_0020, 0x9100_0040);
    let c = compile("a/b", &rules[0], &layout(), None).unwrap();
    assert_eq!(c.tier(), Tier::Unsafe, "a field and a string");
    let info = c.capture("lens").unwrap();
    assert_eq!(info.types, [ArgType::F32, ArgType::U32]);
    let p = Program::new(c.at(), vec![Arc::new(c)]).unwrap();
    let mut raw = guest::Ctx::zeroed();
    raw.x[19] = 0x9100_0000;
    let mut g = GuestCtx::new(&mut raw);
    g.set_vreg_f32(0, 45.0);
    p.apply(&mut g);
    let got = info.buffer.take();
    assert_eq!(got.records.len(), 1);
    let r = got.records[0];
    assert_eq!(r.values(), [u64::from(45.0f32.to_bits()), 7]);
    assert_eq!(r.text(), b"Kokiri", "cut at 6 bytes");
}

#[test]
fn changes_work_at_the_places_width_and_answers_come_from_serial_sites_only() {
    let _turn = crate::turn();
    let id = snapshot::claim(2).unwrap();
    let rules = parse(
        "format = 1\n\
         [[rule]]\nsite = \"camera.lens\"\nwhen = { arg = \"angle\", gt = 10 }\nmin = \"angle\"\nby = 60\n\
         [[rule]]\nsite = \"camera.lens\"\nadd = \"angle\"\nby = 0.5\n",
    )
    .unwrap();
    let c = rules.iter().map(|r| Arc::new(compile("a/b", r, &layout(), Some(id)).unwrap())).collect();
    let p = Program::new(SiteId::by_name("camera.lens").unwrap(), c).unwrap();
    let mut raw = guest::Ctx::zeroed();
    let mut g = GuestCtx::new(&mut raw);
    g.set_vreg_f32(0, 90.0);
    assert_eq!(p.apply(&mut g), None, "an after site: no answer");
    assert_eq!(g.vreg_f32(0), 60.5);
    g.set_vreg_f32(0, 5.0);
    p.apply(&mut g);
    assert_eq!(g.vreg_f32(0), 5.5, "when false: only the add");
    assert_eq!(to_bits(ArgType::U8, Num::I(300)), 44, "wrapped at the width");
    assert_eq!(from_bits(ArgType::I16, 0xffff), Num::I(-1));
    snapshot::release(id);
}

#[test]
fn a_string_through_a_tagged_pointer_is_captured() {
    let _turn = crate::turn();
    // (a name behind a tagged pointer: [[node + 0xe8] & ~3], at most 47 bytes, as the menus' screen names are kept)
    fake::reset();
    let node = 0x9300_0000;
    fake::map(node, 0x1000);
    fake::write_u64(node + 0xe8, (node + 0x200) | 1);
    fake::write_u64(node + 0x200, node + 0x400);
    fake::write(node + 0x400, b"Title\0");
    let rules = parse(
        "format = 1\n[[rule]]\nsite = \"menu.focus\"\ncapture = { name = \"screen\", kind = \"ring\", text = { at = \"[screen+0xe8]&~3:ptr\", max = 47 } }\n",
    )
    .unwrap();
    let c = compile("local/names", &rules[0], &layout(), None).unwrap();
    let info = c.capture("screen").unwrap();
    let p = Program::new(c.at(), vec![Arc::new(c)]).unwrap();
    let mut raw = guest::Ctx::zeroed();
    raw.x[0] = node;
    p.apply(&mut GuestCtx::new(&mut raw));
    let got = info.buffer.take();
    assert_eq!(got.records.iter().map(|r| r.text().to_vec()).collect::<Vec<_>>(), [b"Title".to_vec()]);
}

fn own(name: &str, slot: u32, args: &str, serial: bool, answers: bool) -> OwnSite {
    let args = args.split_whitespace().map(|a| Arg::parse(a).unwrap()).collect();
    OwnSite { name: name.into(), slot, args, serial, answers }
}

#[test]
fn a_rule_names_a_site_of_the_mods_own_by_its_sites_toml_name() {
    let _turn = crate::turn();
    let sites = [own("link.model", 9, "w1:u32:model x19:ptr:actor", false, false)];
    let rules = parse(
        "format = 1\n[[rule]]\nsite = \"link.model\"\nwhen = { arg = \"model\", eq = 3 }\nset = \"model\"\nby = 7\n",
    )
    .unwrap();
    let c = compile_own("local/ww", &rules[0], &sites, &layout(), None).unwrap();
    assert_eq!(c.at(), At::Slot(9));
    assert_eq!(c.site(), None);
    assert_eq!(c.site_name(), "link.model");
    assert_eq!(c.tier(), Tier::Unsafe, "a site of the mod's own is hooks.unsafe, whatever it reaches");
    let p = Program::new(c.at(), vec![Arc::new(c)]).unwrap();
    let mut raw = guest::Ctx::zeroed();
    raw.x[1] = 0xffff_ffff_0000_0003;
    assert_eq!(p.apply(&mut GuestCtx::new(&mut raw)), None);
    assert_eq!(raw.x[1], 7, "read and written as a w register");
    raw.x[1] = 4;
    p.apply(&mut GuestCtx::new(&mut raw));
    assert_eq!(raw.x[1], 4, "when false: unchanged");

    // (another mod's site, or one the build did not place, is not among the mod's own: no site of that name)
    let e = compile("local/ww", &rules[0], &layout(), None).unwrap_err();
    assert!(e.contains("no hook site link.model"), "{e}");
    let bad = parse("format = 1\n[[rule]]\nsite = \"link.model\"\nset = \"slot\"\nby = 1\n").unwrap();
    let e = compile_own("local/ww", &bad[0], &sites, &layout(), None).unwrap_err();
    assert!(e.contains("not one of the site's arguments"), "{e}");
}

#[test]
fn an_own_site_answers_only_where_it_is_serial_and_its_form_reads_one() {
    let _turn = crate::turn();
    let rules = parse("format = 1\n[[rule]]\nsite = \"chest.open\"\nanswer = 1\n").unwrap();
    for (serial, answers, ok) in [(true, true, true), (false, true, false), (true, false, false)] {
        let sites = [own("chest.open", 4, "x0:ptr:chest", serial, answers)];
        let got = compile_own("local/ww", &rules[0], &sites, &layout(), None);
        assert_eq!(got.is_ok(), ok, "serial {serial}, answers {answers}");
        if let Err(e) = got {
            assert!(e.contains("does not take an answer"), "{e}");
        }
    }
    let sites = [own("chest.open", 4, "x0:ptr:chest", true, true)];
    let c = compile_own("local/ww", &rules[0], &sites, &layout(), None).unwrap();
    let p = Program::new(c.at(), vec![Arc::new(c)]).unwrap();
    assert_eq!(p.apply(&mut GuestCtx::new(&mut guest::Ctx::zeroed())), Some(1));
}

#[test]
fn a_slot_and_the_engine_site_of_its_number_keep_apart() {
    let _turn = crate::turn();
    let site = SiteId::by_name("text.letterStep").unwrap();
    let field = Loc::Field { root: 19, offsets: [0x28, 0], deref: false, clear: 0, ty: ArgType::F32 };
    let engine = keep_table(At::Site(site), field).unwrap();
    let slot = keep_table(At::Slot(site.0 as u32), field).unwrap();
    assert!(!Arc::ptr_eq(&engine, &slot), "a slot's keep tables are its own");
    assert!(Arc::ptr_eq(&slot, &keep_table(At::Slot(site.0 as u32), field).unwrap()));
}
