use host_sys::fake;

use super::*;

/// A name of the game's, NUL-ended, in guest memory at `at`.
fn game_name(at: u64, s: &str) -> u64 {
    let mut b = s.as_bytes().to_vec();
    b.push(0);
    fake::write(at, &b);
    at
}

#[test]
fn a_star_matches_any_run_of_bytes_and_nothing_else_does() {
    let m = |p: &str, n: &str| matches(p.as_bytes(), n.as_bytes());
    assert!(m("RctHit_Damage", "RctHit_Damage"));
    assert!(!m("RctHit_Damage", "RctHit_Damage2"), "a name matches all of it");
    assert!(!m("RctHit_Damage", "RctHit_Damag"));
    assert!(m("Enm_*_Die", "Enm_Octorok_Die"));
    assert!(m("Enm_*_Die", "Enm__Die"), "a star takes no byte too");
    assert!(!m("Enm_*_Die", "Enm_Octorok_Die_Smoke"));
    assert!(m("E*_Die_M*", "Enm_Dodongo_Die_Magic"));
    assert!(m("E*_Die_M*", "E_Die_M"));
    assert!(!m("E*_Die_M*", "Enm_Dodongo_Die_Smoke"));
    // (a run that first looks like the pattern's rest, then is not: the star retries further on)
    assert!(m("*_Die_Smoke", "Enm_Die_Die_Smoke"));
    assert!(m("Wpn_Sword_*", "Wpn_Sword_Trail"));
    assert!(m("*Light*", "PointLight_Die"));
    assert!(!m("*Light*", "PointLamp"));
    // (the text before the first star and after the last may not share bytes of the name)
    assert!(!m("ab*ba", "aba"));
    assert!(m("ab*ba", "abba"));
    assert!(m("a*b*c", "aXbYbZc") && !m("a*b*c", "aXcYb"));
    // (the worst case for a matcher that backtracks: here one pass a piece)
    let long = format!("{}b", "a".repeat(NAME_MAX - 1));
    assert!(!m("*a*a*a*a*a*a*a*c", &long));
    assert!(m("*a*a*a*a*a*a*a*b", &long));
}

#[test]
fn names_and_patterns_are_checked() {
    assert!(name_ok("RctHit_Damage") && name_ok("@Blan") && name_ok("x@Blank"));
    assert!(!name_ok("@Blank") && !name_ok("@Blanket"), "the game plays nothing for either");
    assert!(!name_ok("") && !name_ok("a b") && !name_ok("Enm_*") && !name_ok(&"x".repeat(NAME_MAX + 1)));
    assert!(name_ok(&"x".repeat(NAME_MAX)));
    assert!(pattern_ok("Enm_*_Die") && pattern_ok("RctHit_Damage"));
    assert!(!pattern_ok("*") && !pattern_ok("**") && !pattern_ok("") && !pattern_ok("a\tb"));
    assert!(pattern_ok(&"a*".repeat(STARS_MAX)) && !pattern_ok(&"a*".repeat(STARS_MAX + 1)));
}

#[test]
fn the_best_ranked_rule_that_takes_a_name_wins() {
    let rule = |from: &str, to: u64| NameRule { from: from.into(), to };
    let t = NameTable::new(
        &[rule("Enm_Octorok_Die", 1), rule("Enm_*_Die", 2), rule("RctHit_Damage", 3), rule("Enm_Octorok_Die", 4)],
        9,
    );
    assert_eq!(t.lookup(b"Enm_Octorok_Die"), Some(1), "the exact rule ranked first");
    assert_eq!(t.lookup(b"Enm_Dodongo_Die"), Some(2), "the pattern");
    assert_eq!(t.lookup(b"RctHit_Damage"), Some(3));
    assert_eq!(t.lookup(b"RctHit_Guard"), None, "no rule: none");
    // (a pattern ranked ahead of an exact name takes it)
    let t = NameTable::new(&[rule("Enm_*", 5), rule("Enm_Octorok_Die", 6)], 9);
    assert_eq!(t.lookup(b"Enm_Octorok_Die"), Some(5));
    // (of two patterns, the first ranked)
    let t = NameTable::new(&[rule("*_Die", 7), rule("Enm_*", 8)], 9);
    assert_eq!(t.lookup(b"Enm_Octorok_Die"), Some(7));
    assert_eq!(t.lookup(b"Enm_Octorok_Run"), Some(8));
}

/// The links' own "no effect" stays one: a rule that takes its name would play an effect where the game plays none.
#[test]
fn no_rule_takes_the_games_own_no_effect() {
    fake::reset();
    let main = MainThread::for_tests();
    fake::map(0x4000_0000, 0x1000);
    let (hidden, other) = (intern(&main, HIDDEN).expect("kept"), intern(&main, "RctHit_Guard").expect("kept"));
    let blank = game_name(0x4000_0000, "@Blank");
    let trail = game_name(0x4000_0040, "Wpn_Sword_Trail");
    // (the game compares six bytes: a longer name that begins so is none either)
    let blanket = game_name(0x4000_0080, "@Blanket");
    for from in ["*a*", "@*", "@Blank", "@Blanket"] {
        let t = NameTable::new(&[NameRule { from: from.into(), to: other }], hidden);
        let before = counts().replaced;
        assert_eq!((site_name(&t, blank), site_name(&t, blank)), (blank, blank), "{from}");
        assert_eq!(site_name(&t, blanket), blanket, "{from}");
        assert_eq!(counts().replaced, before, "{from}: not counted either");
        assert_eq!(site_name(&t, trail) == other, from == "*a*", "{from}: another name goes by the rule");
    }
}

#[test]
fn the_site_gives_a_rule_s_text_and_the_game_s_otherwise() {
    fake::reset();
    let main = MainThread::for_tests();
    fake::map(0x4000_0000, 0x2000);
    let hidden = intern(&main, HIDDEN).expect("kept");
    let other = intern(&main, "RctHit_Guard").expect("kept");
    let t = NameTable::new(
        &[NameRule { from: "RctHit_Damage".into(), to: other }, NameRule { from: "Enm_*_Smoke".into(), to: hidden }],
        hidden,
    );
    let before = counts();
    let hit = game_name(0x4000_0000, "RctHit_Damage");
    assert_eq!(site_name(&t, hit), other, "replaced: the replacement's text");
    let smoke = game_name(0x4000_0040, "Enm_Die_Smoke");
    assert_eq!(site_name(&t, smoke), hidden, "hidden: the empty text");
    // (again: the same)
    assert_eq!(site_name(&t, smoke), hidden);
    let other_smoke = game_name(0x4000_0143, "Enm_Octorok_Die_Smoke");
    assert_eq!(site_name(&t, other_smoke), hidden, "a name not 8-byte aligned");
    let own = game_name(0x4000_0080, "Enm_Die_Debris");
    assert_eq!(site_name(&t, own), own, "no rule: the game's");
    let filtered = game_name(0x4000_0180, "Wpn_Sword_Trail");
    assert_eq!(site_name(&t, filtered), filtered, "no rule begins with its first byte: the game's");
    let empty = game_name(0x4000_00c0, "");
    assert_eq!(site_name(&t, empty), empty, "an empty name: the game's own nothing");
    // (a name that runs past NAME_MAX, or into memory that cannot be read: the game's)
    fake::write(0x4000_0100, &[b'x'; NAME_MAX + 1]);
    assert_eq!(site_name(&t, 0x4000_0100), 0x4000_0100);
    assert_eq!(site_name(&t, 0x7000_0000), 0x7000_0000);
    // (a name that ends on the next page: read a word at a time)
    let across = game_name(0x4000_0ffa, "RctHit_Damage");
    assert_eq!(site_name(&t, across), other);
    let c = counts();
    assert_eq!(c.replaced - before.replaced, 2);
    assert_eq!(c.hidden - before.hidden, 3);

    // (the texts the game is given: NUL-ended, the same address for the same name)
    assert_eq!(fake::read(other, 13), b"RctHit_Guard\0");
    assert_eq!(fake::read(hidden, 1), b"\0");
    assert_eq!(intern(&main, "RctHit_Guard"), Ok(other));
    assert_eq!(intern(&main, "Enm_*"), Err(NameError::Invalid), "a pattern is no name to give");
}

/// Each name has its own answer, however many were asked for before it. The first two names below have the same 64-bit
/// hash (a memo of answers by hash alone gave the second the first's), and only one of them is the pattern's.
#[test]
fn a_name_never_gets_another_names_answer() {
    let rule = |from: &str, to: u64| NameRule { from: from.into(), to };
    let (taken, not) = (b"Name0000Particle".as_slice(), b"Name0005XarticlE".as_slice());
    let t = NameTable::new(&[rule("Name*Particle", 2)], 9);
    assert_eq!((t.lookup(taken), t.lookup(not)), (Some(2), None));
    let t = NameTable::new(&[rule("Name*Particle", 2)], 9);
    assert_eq!((t.lookup(not), t.lookup(taken)), (None, Some(2)), "asked the other way round");
    // (as exact names: the map compares them)
    let t = NameTable::new(&[rule("Name0000Particle", 3), rule("Name0005XarticlE", 4)], 9);
    assert_eq!((t.lookup(taken), t.lookup(not)), (Some(3), Some(4)));

    let t = NameTable::new(&[rule("Enm_*_Die", 2), rule("Enm_Octorok_Die", 1), rule("*_Smoke", 3)], 9);
    for i in 0..5000 {
        assert_eq!(t.lookup(format!("Enm_{i}_Die").as_bytes()), Some(2), "{i}");
        assert_eq!(t.lookup(format!("Fx{i}_Smoke").as_bytes()), Some(3), "{i}");
        assert_eq!(t.lookup(format!("Enm_{i}_Run").as_bytes()), None, "{i}");
    }
    assert_eq!(t.lookup(b"Enm_Octorok_Die"), Some(2), "the pattern ranked first, before the exact name");
    let exact = NameTable::new(&[rule("RctHit_Damage", 4)], 9);
    assert_eq!(exact.lookup(b"RctHit_Damage"), Some(4));
    assert_eq!(exact.lookup(b"RctHit_Guard"), None);
    assert_eq!(exact.lookup(b"Wpn_Swing"), None, "a first byte no rule begins with");
}

#[test]
fn a_full_pool_or_system_region_refuses_a_name() {
    fake::reset();
    fake::set_build("t", crate::layout::queries::BUILD);
    let main = MainThread::for_tests();
    fake::set_sys_fail(true);
    assert_eq!(intern(&main, "RctHit_Guard"), Err(NameError::NoMemory));
    fake::set_sys_fail(false);
    for i in 0..NAMES_MAX {
        assert!(intern(&main, &format!("Name{i}")).is_ok(), "{i}");
    }
    assert_eq!(intern(&main, "OneMore"), Err(NameError::Full));
    // (the empty text has had its place from the start: a hide is given it, and the rules are published, all the same)
    assert!(intern(&main, HIDDEN).is_ok(), "a hide in a full pool");
    let to = intern(&main, "Name7").expect("kept");
    assert_eq!(publish(&main, &[NameRule { from: "RctHit_*".into(), to }]), 1, "rules in a full pool");
    assert_eq!(publish(&main, &[]), 0);
    assert!(intern(&main, "Name7").is_ok(), "one kept already is no more");
}

#[test]
fn the_rules_are_published_when_they_change_and_taken_back_when_none_stand() {
    fake::reset();
    fake::set_build("t", crate::layout::queries::BUILD);
    let main = MainThread::for_tests();
    let Some(id) = game_sites::TableId::by_name(TABLE) else { panic!("the table is named in sites.toml") };
    fake::map(0x4000_0000, 0x1000);
    let to = intern(&main, "RctHit_Guard").expect("kept");
    let hit = game_name(0x4000_0000, "RctHit_Damage");
    let site = || game_sites::rules::with_published::<NameTable, _>(id, |t| t.map(|t| site_name(t, hit)));
    assert_eq!(site(), None, "nothing up at first");
    let rules = [NameRule { from: "RctHit_Damage".into(), to }];
    assert_eq!(publish(&main, &rules), 1);
    assert_eq!(site(), Some(to));
    let ptr = game_sites::rules::with_published::<NameTable, _>(id, |t| t.map(std::ptr::from_ref));
    assert_eq!(publish(&main, &rules), 1, "the same rules again");
    let again = game_sites::rules::with_published::<NameTable, _>(id, |t| t.map(std::ptr::from_ref));
    assert_eq!(ptr, again, "not published again");
    assert_eq!(publish(&main, &[NameRule { from: "Other".into(), to }]), 1);
    assert_eq!(site(), Some(hit), "another rule: the game's name");
    assert_eq!(publish(&main, &[]), 0);
    assert_eq!(site(), None, "none: the table taken back");
}
