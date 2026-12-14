use super::*;

/// A synthetic progress.sav (no game data): header, a Bool section, an Enum section, the key section's entry, then the
/// 64-bit key list.
fn save(flags: &[(u32, u32)], quests: &[(u32, u32)], keys: &[u64]) -> Vec<u8> {
    let mut table = vec![(0, 0)];
    table.extend(flags);
    table.push((0, 6));
    table.extend(quests);
    table.extend([(0, KEYS_SECTION), (KEYS_ENTRY, 0)]);
    let end = 0x20 + table.len() * 8;
    let mut d = vec![0u8; 0x20];
    d[..4].copy_from_slice(&MAGIC.to_le_bytes());
    d[8..12].copy_from_slice(&(end as u32).to_le_bytes());
    for (h, v) in table {
        d.extend(h.to_le_bytes());
        d.extend(if h == KEYS_ENTRY { end as u32 } else { v }.to_le_bytes());
    }
    for k in keys.iter().chain([&0]) {
        d.extend(k.to_le_bytes());
    }
    d
}

/// The shipped catalogue, its references resolved against made-up placements (no game data).
fn shipped() -> Catalogue {
    let r = resolve(SOURCE, &test_placements(SOURCE));
    assert!(r.unresolved.is_empty(), "{:?}", r.unresolved);
    Catalogue::read(&r.text).unwrap()
}

/// One catalogue line (chapter 0, a place, a test, its needs and its effects), read as Longshot reads it.
fn line(test: &str, needs: &str, effects: &str) -> Item {
    let text = format!("#chapter\t0\nchest.field.l\t0\tField\tField\tchest\titem\t{test}\t{needs}\t{effects}\n");
    Catalogue::read(&text).unwrap().items.remove(0)
}

#[test]
fn the_hash_is_murmur3_x86_32_with_seed_0() {
    assert_eq!(hash(b""), 0);
    assert_eq!(hash(b"hello"), 0x248b_fa47);
    assert_eq!(hash(b"The quick brown fox jumps over the lazy dog"), 0x2e4f_f723);
}

#[test]
fn the_built_in_catalogue_reads() {
    let c = shipped();
    assert!(c.chapters >= 11 && c.items.len() > 400);
    assert!(c.items.iter().all(|i| i.chapter < c.chapters));
    assert!(c.hashes.len() > 300 && c.keys.len() > 200, "{} flags, {} keys", c.hashes.len(), c.keys.len());
}

/// Every line, chapter, area, kind and reward has its name in English and in French; English has every key French has.
#[test]
fn every_text_of_the_built_in_catalogue_is_written() {
    let c = shipped();
    let keys = c
        .items
        .iter()
        .map(|i| i.id.clone())
        .chain((0..c.chapters).map(|n| format!("chapter.{n}")))
        .chain(c.places.iter().chain(c.items.iter().map(|i| &i.place)).map(|p| format!("place.{p}")))
        .chain(AREA_ORDER.iter().map(|a| format!("place.{a}")))
        .chain(KINDS.iter().map(|k| format!("kind.{}", k.0)))
        .chain(REWARDS.iter().map(|r| format!("reward.{}", r.0)))
        .chain(NEEDS_WORDS.iter().map(|w| format!("needs.{w}")));
    for k in keys {
        for (n, l) in LANGUAGES.iter().enumerate() {
            assert!(STRINGS[n].get(&k).is_some_and(|t| !t.is_empty()), "{k} in {l}");
        }
    }
    assert!(STRINGS[1].keys().all(|k| STRINGS[0].contains_key(k)), "a French key English lacks");
    let id = &c.items[0].id;
    assert_eq!(text("fr-CA", id), text("fr", id), "a language's part before -");
    assert_eq!(text("ja", id), text("en", id), "a language without its texts: English");
    assert_eq!(text("en", "no.such.key"), None);
}

/// A heart line has a reward text of its own exactly when it is a Heart Container (its effects give a container): the
/// Progress mod's rule for its group of bosses, the Pieces of Heart saying what they give by their kind.
#[test]
fn a_heart_line_has_a_reward_text_when_it_is_a_heart_container() {
    let c = shipped();
    let mut containers = 0;
    for i in c.items.iter().filter(|i| i.kind == "heart") {
        let container = i.effects.split(';').any(|op| op.trim().starts_with("container "));
        containers += usize::from(container);
        for (n, l) in LANGUAGES.iter().enumerate() {
            assert_eq!(STRINGS[n].contains_key(&format!("{}.reward", i.id)), container, "{} in {l}", i.id);
        }
    }
    assert_eq!(containers, 8, "a boss's each");
}

/// The names of the kinds a list says by its icon and group are short ("Cliff Chest", not "Piece of Heart: Cliff
/// Chest"), and each such kind has its word (`named.<kind>`) for where a name shows alone: a name never starts with it,
/// so the word and the name never say it twice. The Skulltula House's rewards (quests) alike.
#[test]
fn the_short_names_never_repeat_their_kinds_word() {
    let c = shipped();
    let (en, fr) = (&STRINGS[0], &STRINGS[1]);
    for i in &c.items {
        let house = i.kind == "quest" && i.id.split('.').nth(2).is_some_and(|n| n.starts_with("skulltula_house"));
        let named = if house {
            "skulltula_house"
        } else if en.contains_key(&format!("{}.reward", i.id)) && i.kind == "heart" {
            "boss"
        } else {
            &i.kind
        };
        let Some(word_en) = en.get(&format!("named.{named}")) else { continue };
        for (strings, word, l) in [(en, word_en, "en"), (fr, &fr[&format!("named.{named}")], "fr")] {
            let name = strings[&i.id].to_lowercase();
            assert!(!name.starts_with(&word.to_lowercase()), "{} in {l}: {name:?} says its kind ({word})", i.id);
            assert!(
                !name.is_empty() && strings[&i.id].chars().next().is_some_and(|ch| !ch.is_lowercase()),
                "{} in {l}: a capital",
                i.id
            );
        }
    }
    for k in ["chest", "boss", "heart", "fairy", "bean", "skulltula", "skulltula_house", "trade"] {
        assert!(en.contains_key(&format!("named.{k}")) && fr.contains_key(&format!("named.{k}")), "named.{k}");
    }
}

/// The kinds, rewards and areas are API too, in the order the Progress lists show them (the launcher's page takes it
/// from the game), with the names it showed.
#[test]
fn the_kinds_rewards_and_areas_keep_their_order_and_names() {
    let kinds: Vec<&str> = KINDS.iter().map(|k| k.0).collect();
    let rewards: Vec<&str> = REWARDS.iter().map(|r| r.0).collect();
    assert_eq!(kinds, ["story", "quest", "minigame", "trade", "chest", "heart", "fairy", "bean", "poe", "skulltula"]);
    assert_eq!(rewards, ["item", "heart", "skulltula", "fairy", "rupees", "dungeon", "upgrade", "other"]);
    assert_eq!(REWARD_IN_NAME, ["heart", "skulltula", "fairy", "bean", "poe"]);
    assert_eq!(NEEDS_WORDS, ["adult_only", "child_only", "adult_has", "adult", "child", "or"]);
    assert_eq!(
        AREA_ORDER.join(" "),
        "KokiriForest InsideTheDekuTree LostWood SacredForestMeadow HyruleField LonLonRanch Market HyruleCastle \
         KakarikoVillage Graveyard DeathMountainTrail GoronCity DodongoCavern DeathMountainCrater ZoraRiver ZoraDomain \
         ZoraFountain InsideJabuJabuBelly LakeHylia TimeTemple ForestTemple BossRush FireTemple IceCavern WaterTemple \
         BottomOfTheWell ShadowTemple GerudoValley GerudoFortress GerudoTrainingGround HountedWasteland DesertColossus \
         SpiritTemple GanonCastle InsideGanonCastle"
    );
    let names = |prefix: &str, keys: &[&str], language: &str| -> Vec<&'static str> {
        keys.iter().map(|k| text(language, &format!("{prefix}.{k}")).unwrap_or("")).collect()
    };
    // (the English labels the crate keeps beside them are the same texts)
    assert_eq!(names("kind", &kinds, "en"), KINDS.iter().map(|k| k.1).collect::<Vec<_>>());
    assert_eq!(names("reward", &rewards, "en"), REWARDS.iter().map(|r| r.1).collect::<Vec<_>>());
    assert_eq!(
        names("kind", &kinds, "en"),
        [
            "Story",
            "Side quests",
            "Minigames",
            "Trades",
            "Chests",
            "Pieces of Heart and containers",
            "Great Fairies",
            "Magic beans",
            "Big Poes",
            "Gold Skulltulas"
        ]
    );
    assert_eq!(
        names("reward", &rewards, "en"),
        [
            "One-off items",
            "Pieces of Heart and containers",
            "Gold Skulltulas",
            "Great Fairy gifts",
            "Rupees",
            "Keys and dungeon items",
            "Ammo and upgrades",
            "Everything else"
        ]
    );
    assert_eq!(names("reward", &rewards, "fr")[7], "Tout le reste");
    assert_eq!(text("fr", "needs.or"), Some("ou"));
    assert!(text("en", "needs.adult_only").is_some_and(|w| w.split('|').any(|i| i == "hookshot")));
}

/// A caption's scene gives the area the save was made in.
#[test]
fn a_caption_tells_the_area_of_its_save() {
    let mut d = vec![0u8; 2000];
    d[..4].copy_from_slice(&[4, 3, 2, 1]);
    d[684..684 + 25].copy_from_slice(b"Graveyard/Graveyard_Child");
    d[748..748 + 15].copy_from_slice(b"Graveyard_Child");
    assert_eq!(caption_area(&d).as_deref(), Some("Graveyard"));
    assert_eq!(caption_area(&d[..CAPTION_READ]).as_deref(), Some("Graveyard"), "what is read of it");
    assert_eq!(caption_area(&d[..800]), None, "cut short, its scene whole: the host reads no caption there either");
    assert_eq!(caption_area(&d[..CAPTION_READ - 1]), None, "a byte short of the host's header");
    let mut other = d.clone();
    other[0] = 5;
    assert_eq!(caption_area(&other), None, "another layout");
    other = d.clone();
    other[690] = 0xc3;
    assert_eq!(caption_area(&other), None, "not text");
    other = d.clone();
    other[750] = 0x01;
    assert_eq!(caption_area(&other), None, "the map's name not text: the host's check too");
    d[684..748].fill(0);
    assert_eq!(caption_area(&d), None, "no scene");
}

/// The ids are API: kind.area.name, each once, and the first lines' as shipped (a renamed id breaks the mods and the
/// saved achievements that name it).
#[test]
fn the_built_in_ids_are_named_and_stable() {
    let c = shipped();
    assert_eq!(c.items[0].id, "story.kokiri_forest.link_wakes_up");
    assert!(c.line("chest.shadow_temple.invisible_floormaster_chest").is_some());
    assert!(c.line("skulltula.zora_river.behind_the_rocks_at_the_rivers_end").is_some());
    for i in &c.items {
        assert!(i.id.starts_with(&format!("{}.", i.kind)), "{}", i.id);
    }
}

#[test]
fn a_catalogue_with_a_bad_id_kind_or_reward_does_not_read() {
    let read = |l: &str| Catalogue::read(&format!("#chapter\t0\n{l}\n")).map(|_| ()).map_err(|e| e.to_string());
    assert!(read("chest.field.a\t0\tField\tField\tchest\titem\tbool A 0\t\t").is_ok());
    assert!(read("Chest.field.a\t0\tField\tField\tchest\titem\tbool A 0\t\t").is_err(), "upper case");
    assert!(read("chest.a\t0\tField\tField\tchest\titem\tbool A 0\t\t").is_err(), "two parts");
    assert!(read("heart.field.a\t0\tField\tField\tchest\titem\tbool A 0\t\t").is_err(), "not the id's kind");
    assert!(read("chest.field.a\t0\tField\tField\tchest\tgold\tbool A 0\t\t").is_err(), "no such reward");
    assert!(read("chest.field.a\t1\tField\tField\tchest\titem\tbool A 0\t\t").is_err(), "no chapter 1");
    let twice = "chest.field.a\t0\tField\tField\tchest\titem\tbool A 0\t\t";
    assert!(read(&format!("{twice}\n{twice}")).is_err(), "an id twice");
}

#[test]
fn a_lines_state_and_the_places_and_values_it_reads() {
    let (sword, chest) = (hash(b"IsGet.Weapon_Sword"), hash(b"IsTreasureBoxOpen.1234"));
    let l = line("bool IsTreasureBoxOpen.1234 0/gs 100", "bool IsGet.Weapon_Sword 0", "");
    assert_eq!(l.placements, [1234, 100, 102], "a chest's id, a Gold Skulltula's two");
    assert_eq!(line("not key 7", "", "").placements, Vec::<u64>::new(), "no place under not");
    assert_eq!(line("bool IsPlantedMagicBean_SmallFarm.56 0", "", "").placements, [56], "a bean soil's id");
    let with = |flags: &[(u32, u32)], keys: &[u64]| Save::read(&save(flags, &[], keys)).unwrap();
    assert_eq!(l.state(&with(&[(sword, 0), (chest, 0)], &[])), State::Locked);
    assert_eq!(l.state(&with(&[(sword, 1), (chest, 0)], &[])), State::Available);
    assert_eq!(l.state(&with(&[(sword, 0), (chest, 0)], &[102])), State::Done, "done, its needs not met: done");
    let c =
        Catalogue::read("#chapter\t0\nchest.field.a\t0\tField\tField\tchest\titem\tgs 100/bool B 0\tnot min C 0 3\t\n")
            .unwrap();
    assert_eq!((c.hashes.len(), c.keys.as_slice()), (2, &[100u64, 102][..]));
    assert_eq!(c.items[0].needs_text, [[["not min C 0 3"]]]);
}

/// The shipped catalogue names its flags: no token in a test is a bare hash (a number past what a value holds).
#[test]
fn the_built_in_catalogue_names_its_flags() {
    let text = include_str!("../data/catalogue.tsv");
    for (n, l) in text.lines().enumerate().filter(|(_, l)| !l.starts_with('#') && !l.is_empty()) {
        let col: Vec<&str> = l.split('\t').collect();
        let tests = col[6].split('/').chain(col[7].split(['|', ';', '/']));
        for test in tests.map(|t| t.trim_start_matches("not ")) {
            if test.starts_with("key ") || test.starts_with("gs ") {
                continue;
            }
            for t in test.split(' ') {
                assert!(!t.parse::<u64>().is_ok_and(|v| v > 0xffff), "line {}: {t} in {test:?}", n + 1);
            }
        }
    }
}

/// The shipped catalogue holds no placement id (the game's data): its tests, needs and effects name placements by
/// reference only, each reference well formed, and the outline reads without the player's game.
#[test]
fn the_built_in_catalogue_holds_no_placement_id() {
    for (n, l) in SOURCE.lines().enumerate().filter(|(_, l)| !l.starts_with('#') && !l.is_empty()) {
        for c in l.split('\t').skip(6) {
            // (a whole word may be a 32-bit flag hash whose name is not known, as the bottles held; a placement id is
            // 64-bit, and never a key's, a Gold Skulltula's or a part of a flag name)
            let words: Vec<&str> = c.split(' ').collect();
            for (i, w) in words.iter().enumerate() {
                let hash = w.bytes().all(|b| b.is_ascii_digit())
                    && w.parse::<u32>().is_ok()
                    && !matches!(words.get(i.wrapping_sub(1)), Some(&"key" | &"gs"));
                let digits = w.split(|ch: char| !ch.is_ascii_digit()).map(str::len).max().unwrap_or(0);
                assert!(hash || digits < 9, "line {}: a number of {digits} digits in {c:?}", n + 1);
            }
            for s in c.split('@').skip(1) {
                assert!(reference(s).is_some(), "line {}: @{s}", n + 1);
            }
        }
    }
    assert!(references(SOURCE).len() > 100);
    let outline = OUTLINE.as_ref().unwrap();
    assert_eq!(outline.items.len(), shipped().items.len());
    assert!(outline.items.iter().any(|i| i.placements.is_empty() && i.effects.is_empty()), "nothing resolved");
}

/// A reference is resolved from the placements given: the only one, or the rank-th by id, plus an offset; one that is
/// not there (or ambiguous, without a rank) is 0, and its line loses its effects so it is never marked.
#[test]
fn a_reference_resolves_from_the_players_placements() {
    let placements: Placements =
        [(("Field".into(), "Chest".into()), vec![30, 10, 20, 10]), (("Field".into(), "Heart".into()), vec![7])].into();
    let text = "#chapter\t0\n\
                chest.field.a\t0\tField\tField\tchest\titem\tbool IsTreasureBoxOpen.@Field:Chest:2 0\t\tset IsTreasureBoxOpen.@Field:Chest:2 1\n\
                heart.field.b\t0\tField\tField\theart\theart\tkey @Field:Heart\tkey @Field:Chest:3\tkey @Field:Heart ; key @Field:Heart+2\n\
                heart.field.c\t0\tField\tField\theart\theart\tgs @Field:Heart-2\t\tkey @Field:Chest\n\
                heart.field.d\t0\tField\tField\theart\theart\tkey @Cave:Heart\t\tkey @Cave:Heart";
    assert_eq!(
        references(text),
        [("Cave".into(), "Heart".into()), ("Field".into(), "Chest".into()), ("Field".into(), "Heart".into())]
    );
    let r = resolve(text, &placements);
    let lines: Vec<Vec<&str>> = r.text.lines().skip(1).map(|l| l.split('\t').collect()).collect();
    assert_eq!(lines[0][6..], ["bool IsTreasureBoxOpen.20 0", "", "set IsTreasureBoxOpen.20 1"], "by id, the 2nd");
    assert_eq!(lines[1][6..], ["key 7", "key 30", "key 7 ; key 9"], "the only one; the 3rd; an offset");
    assert_eq!(lines[2][6..], ["never", "", ""], "Field:Chest has three: no rank, no id, the line unresolved");
    assert_eq!(lines[3][6..], ["never", "", ""], "a map the game lacks");
    assert_eq!(r.unresolved, ["@Cave:Heart", "@Field:Chest"]);
    let c = Catalogue::read(&r.text).unwrap();
    assert_eq!((c.items[0].placements.as_slice(), c.items[3].placements.as_slice()), (&[20u64][..], &[][..]));
    assert!(!c.items[3].can_mark() && c.items[1].can_mark());
    assert!(Catalogue::read(text).is_err(), "a text not resolved is refused, not read with its references hashed");
}

/// A line one of whose references is missing is unresolved whole, as the Lost Woods bridge chest's two maps when the
/// game lacks one: never done through the alternative that resolved (nor through a `not`), never marked.
#[test]
fn a_line_with_one_reference_of_two_missing_is_never_done() {
    let placements: Placements = [(("Field".into(), "Chest".into()), vec![10])].into();
    let text = "#chapter\t0\n\
                chest.field.a\t0\tField\tField\tchest\titem\tbool IsTreasureBoxOpen.@Field:Chest 0/bool IsTreasureBoxOpen.@Cave:Chest 0\t\tset IsTreasureBoxOpen.@Field:Chest 1\n\
                chest.field.b\t0\tField\tField\tchest\titem\tnot bool IsTreasureBoxOpen.@Cave:Chest 0\t\t";
    let r = resolve(text, &placements);
    assert_eq!(r.unresolved, ["@Cave:Chest"]);
    let c = Catalogue::read(&r.text).unwrap();
    let opened = Save::read(&save(&[(hash(b"IsTreasureBoxOpen.10"), 1)], &[], &[])).unwrap();
    for i in &c.items {
        assert!(!i.done(&opened), "{}: {}", i.id, i.test_text);
        assert!(i.placements.is_empty() && !i.can_mark(), "{}", i.id);
    }
}

/// Every Piece of Heart line gives exactly one Piece of Heart when marked, minigame rewards included (Fishing Pond and
/// the Lab Diving Test are given by the minigame's code, not by a scene).
#[test]
fn each_piece_of_heart_line_gives_one_piece() {
    let c = shipped();
    // (a heart line with no reward text of its own: a Heart Container has one)
    let pieces: Vec<&Item> =
        c.items.iter().filter(|i| i.kind == "heart" && !STRINGS[0].contains_key(&format!("{}.reward", i.id))).collect();
    assert!(pieces.len() >= 36);
    for i in pieces {
        let n = i.effects.split(';').filter(|o| o.trim().starts_with("piece ")).count();
        assert_eq!(n, 1, "{}: {}", i.id, i.effects);
    }
}

#[test]
fn a_name_reads_as_its_hash() {
    let (chest, step, after) = (hash(b"IsGet.Obj_Example"), hash(b"Step_Example"), hash(b"Done"));
    let s = Save::read(&save(&[(chest, 1)], &[(step, after)], &[])).unwrap();
    assert!(line("bool IsGet.Obj_Example 0", "", "").done(&s));
    assert!(line("enum Step_Example Start Done", "", "").done(&s));
    assert!(!line("enum Step_Example Start Later", "", "").done(&s));
    assert!(line("bool 99 0", "", "").done(&Save::read(&save(&[(99, 1)], &[], &[])).unwrap()), "digits: a number");
}

#[test]
fn a_save_cut_short_or_in_another_format_does_not_read() {
    let d = save(&[(7, 1)], &[], &[5]);
    assert!(Save::read(&d).is_some());
    assert!(Save::read(&d[..d.len() - 4]).is_none(), "the key list must end with its 0");
    assert!(Save::read(b"not a save at all, not even close").is_none());
}

#[test]
fn a_flag_missing_from_the_save_reads_as_its_default_and_a_missing_key_as_not_done() {
    let s = Save::read(&save(&[], &[], &[])).unwrap();
    assert!(!line("bool Missing 0", "", "").done(&s));
    assert!(line("bool Missing 1", "", "").done(&s));
    assert!(!line("key 12345678901234", "", "").done(&s));
}

#[test]
fn completing_a_line_writes_what_the_game_gives() {
    // a chest (its flag), a bag held (wallet 200), a counter, the rupees, a key, and the heart fields
    let (chest, wallet, wallet_big, bombs, rupees, pieces, life, max) = (1, 2, 3, 4, 5, 6, 7, 8);
    let d = save(
        &[(chest, 0), (wallet, 1), (wallet_big, 0), (bombs, 18), (rupees, 190), (pieces, 3), (life, 20), (max, 24)],
        &[],
        &[9],
    );
    let read = |d: &[u8]| Save::read(d).unwrap();
    let l = line(
        &format!("bool {chest} 0"),
        "",
        &format!(
            "set {chest} 1 ; stock {rupees} 20 bag:{wallet}=200,{wallet_big}=500|base:99 ; stock {bombs} 5 max:20 ; \
             key 5 ; piece {pieces} {life} {max}"
        ),
    );
    let s = read(&complete(&d, &l).unwrap());
    assert!(l.done(&s));
    assert_eq!(s.values[&rupees], 200, "the wallet held caps the rupees");
    assert_eq!(s.values[&bombs], 20, "a counter stops at its cap");
    assert_eq!(
        (s.values[&pieces], s.values[&max], s.values[&life]),
        (0, 28, 28),
        "four pieces make a heart, hearts full"
    );
    assert_eq!(s.keys, HashSet::from([5, 9]));
    // sorted in the file, as the game writes it (a key out of order is ignored when the game loads the save)
    let done = complete(&d, &l).unwrap();
    assert_eq!(key_list(&done, keys_start(&done).unwrap()).unwrap().0, [5, 9]);
    // done already: no going back, nothing written again
    assert!(complete(&complete(&d, &l).unwrap(), &l).is_err());
}

#[test]
fn completing_a_line_refuses_a_save_with_data_after_the_key_list() {
    let chest = 1;
    let l = line(&format!("bool {chest} 0"), "", &format!("set {chest} 1 ; key 5"));
    let d = save(&[(chest, 0)], &[], &[9]);
    assert!(complete(&d, &l).is_ok());
    // the list grows by a key: what follows it would move under any offset that pointed there
    let mut after = d.clone();
    after.extend([1u8; 8]);
    assert!(complete(&after, &l).is_err_and(|e| e.to_string().contains("after the key list")));
}

#[test]
fn completing_a_line_by_names_writes_the_named_fields() {
    let (chest, quest) = (hash(b"IsTreasureBoxOpen.Example"), hash(b"Step_Example"));
    let (start, done) = (hash(b"Start"), hash(b"Done"));
    let d = save(&[(chest, 0)], &[(quest, start)], &[]);
    let l = line(
        "bool IsTreasureBoxOpen.Example 0",
        "",
        "set IsTreasureBoxOpen.Example 1 ; step Step_Example Done Start,Done",
    );
    let s = Save::read(&complete(&d, &l).unwrap()).unwrap();
    assert_eq!((s.values[&chest], s.values[&quest]), (1, done));
}

#[test]
fn a_quest_moves_on_only_from_where_it_is_and_never_back() {
    let (step, flag, other) = (0x51, 0x52, 0x53);
    let (a, b, c, done) = (10, 11, 12, 13);
    let order = format!("{a},{b},{c},{done}");
    let effects = format!(
        "from {step} {b} {order} ; set {flag} 1 ; step {step} {b} {order} ; \
         from {step} {done} {order} ; set {other} 1 ; step {step} {done} {order}"
    );
    let l = line(&format!("enum {step} {a} {done}"), "", &effects);
    // the quest at step c already: what step b's scenes write is not written again, the rest is
    let d = save(&[(flag, 0), (other, 0)], &[(step, c)], &[]);
    let s = Save::read(&complete(&d, &l).unwrap()).unwrap();
    assert_eq!((s.values[&flag], s.values[&other], s.values[&step]), (0, 1, done));
}

/// A shipped line, its needs dropped, and a save holding every flag its effects name at 0 but `set`: the line's mark
/// read back as the save's values.
fn marked(id: &str, set: &[(&str, u32)]) -> Result<HashMap<u32, u32>> {
    let mut item = shipped().items.into_iter().find(|i| i.id == id).unwrap();
    item.needs.clear();
    let mut values: Vec<(u32, u32)> = item
        .effects
        .split([' ', ';', ',', ':', '&', '='])
        .filter(|t| t.contains('.') || t.contains('_') || t.bytes().all(|b| b.is_ascii_digit()) && t.len() > 3)
        .map(|t| (value(t).unwrap(), 0))
        .collect();
    values.sort_unstable();
    values.dedup();
    for (name, v) in set {
        let h = value(name).unwrap();
        values.iter_mut().find(|(k, _)| *k == h).unwrap().1 = *v;
    }
    Ok(Save::read(&complete(&save(&values, &[], &[]), &item)?).unwrap().values)
}

#[test]
fn a_bottle_reward_gives_a_bottle_in_the_first_free_slot() {
    let slot = |x: char, m: &str| value(&format!("PlayerStatus.AssignableItem.BottleInfo.Bottle{x}.{m}")).unwrap();
    let held = 0x8a5e_eacf;
    // no bottle yet: slot A takes it, empty, and the HUD's count reads 1
    let v = marked("minigame.kakariko_village.kakarikos_cucco_lady", &[]).unwrap();
    assert_eq!((v[&slot('A', "IsValid")], v[&slot('A', "BottleItem")], v[&held]), (1, hash(b"Empty"), 1));
    assert_eq!(v[&slot('B', "IsValid")], 0);
    // two held (one with a fairy): the third slot takes Talon's milk, the two others untouched
    let two = [
        ("PlayerStatus.AssignableItem.BottleInfo.BottleA.IsValid", 1),
        ("PlayerStatus.AssignableItem.BottleInfo.BottleA.BottleItem", hash(b"Fairy")),
        ("PlayerStatus.AssignableItem.BottleInfo.BottleB.IsValid", 1),
        ("2321476303", 2),
    ];
    let v = marked("minigame.lon_lon_ranch.talons_super_cuccos", &two).unwrap();
    assert_eq!((v[&slot('C', "IsValid")], v[&slot('C', "BottleItem")], v[&held]), (1, hash(b"MaxMilk"), 3));
    assert_eq!(v[&slot('A', "BottleItem")], hash(b"Fairy"));
    let v = marked("quest.market.potion_shop_empty_bottle", &two).unwrap();
    assert_eq!((v[&slot('C', "IsValid")], v[&slot('C', "BottleItem")]), (1, hash(b"Empty")));
    // every slot held: refused, rather than a bottle that does not show
    let all: Vec<(String, u32)> =
        "ABCDE".chars().map(|x| (format!("PlayerStatus.AssignableItem.BottleInfo.Bottle{x}.IsValid"), 1)).collect();
    let all: Vec<(&str, u32)> = all.iter().map(|(n, v)| (n.as_str(), *v)).collect();
    assert!(marked("minigame.kakariko_village.kakarikos_cucco_lady", &all).is_err());
}

#[test]
fn a_bomb_bag_prize_gives_the_next_bag_and_fills_it() {
    let (small, medium, large) = ("IsGet.Item_BombBag_Small", "IsGet.Item_BombBag_Medium", "IsGet.Item_BombBag_Large");
    let (bombs, chus) =
        (value("PouchData.Item_Bomb.StockNum").unwrap(), value("PouchData.Item_Bombchu.StockNum").unwrap());
    let bags = |v: &HashMap<u32, u32>| [small, medium, large].map(|b| v[&value(b).unwrap()]);
    for id in ["minigame.goron_city.the_rolling_goron_bomb_bag", "minigame.market.bombchu_bowling_level_2"] {
        // the small bag: the medium one, its get event played, bombs filled to 30
        let v = marked(id, &[(small, 1), ("PouchData.Item_Bomb.StockNum", 5)]).unwrap();
        assert_eq!(bags(&v), [1, 1, 0], "{id}");
        assert_eq!(v[&value("HavePlayedGetEvent.Item_BombBag_Medium").unwrap()], 1, "{id}");
        assert_eq!((v[&bombs], v[&chus]), (30, 30), "{id}");
        // the medium bag: the large one, 40
        let v = marked(id, &[(small, 1), (medium, 1)]).unwrap();
        assert_eq!(bags(&v), [1, 1, 1], "{id}");
        assert_eq!(v[&value("HavePlayedGetEvent.Item_BombBag_Large").unwrap()], 1, "{id}");
        assert_eq!(v[&bombs], 40, "{id}");
    }
}

#[test]
fn a_line_not_feasible_or_without_effects_is_refused() {
    let (flag, need, bottle_ok, bottle) = (1, 2, 3, 4);
    let d = save(&[(flag, 0), (need, 0), (bottle_ok, 1), (bottle, 50)], &[], &[]);
    let needs = line(&format!("bool {flag} 0"), &format!("bool {need} 0"), &format!("set {flag} 1"));
    assert!(complete(&d, &needs).is_err(), "its needs are not met");
    let negated = line(&format!("bool {flag} 0"), &format!("not bool {need} 0"), &format!("set {flag} 1"));
    assert!(complete(&d, &negated).is_ok(), "\"not\" asks for something not done");
    assert!(complete(&d, &line(&format!("bool {flag} 0"), "", "")).is_err(), "no known effects");
    let poe = line(&format!("bool {flag} 0"), "", &format!("set {flag} 1 ; bottle {bottle_ok}:{bottle} 50 60"));
    let s = Save::read(&complete(&d, &poe).unwrap()).unwrap();
    assert_eq!(s.values[&bottle], 60, "the empty bottle filled");
    // no empty bottle: the line is still done (a Big Poe is sold, its bottle empties again), no bottle touched
    let full = save(&[(flag, 0), (bottle_ok, 1), (bottle, 60)], &[], &[]);
    let s = Save::read(&complete(&full, &poe).unwrap()).unwrap();
    assert_eq!((s.values[&flag], s.values[&bottle]), (1, 60));
}

#[test]
fn one_thing_kept_in_two_fields_is_done_by_either() {
    // the same chest seen from two maps: the game writes the field of the map it was opened from
    let (from_woods, from_forest) = (1, 2);
    let chest = line(&format!("bool {from_woods} 0/bool {from_forest} 0"), "", "");
    assert!(chest.done(&Save::read(&save(&[(from_woods, 0), (from_forest, 1)], &[], &[])).unwrap()));
    assert!(!chest.done(&Save::read(&save(&[(from_woods, 0), (from_forest, 0)], &[], &[])).unwrap()));
}

#[test]
fn a_line_is_feasible_when_one_path_meets_all_its_needs() {
    let (sword, boots, bow) = (1, 2, 3);
    let b = line("bool 10 0", &format!("bool {sword} 0;bool {boots} 0|bool {bow} 0"), "");
    let with = |flags: &[(u32, u32)]| Save::read(&save(flags, &[], &[])).unwrap();
    assert!(!b.feasible(&with(&[(sword, 1), (boots, 0), (bow, 0)])));
    assert!(b.feasible(&with(&[(sword, 1), (boots, 1), (bow, 0)])));
    assert!(b.feasible(&with(&[(sword, 0), (boots, 0), (bow, 1)])));
}

/// The windmill's Piece of Heart is on a platform reached by the exit of Dampé's race, which takes the Hookshot (or the
/// Longshot): an adult with neither has it locked, with either it is feasible.
#[test]
fn the_windmills_piece_of_heart_needs_the_hookshot_or_the_longshot() {
    let c = shipped();
    let (_, windmill) = c.line("heart.kakariko_village.windmill").unwrap();
    let (master, hook, long) =
        (hash(b"IsGet.Weapon_Sword_Master"), hash(b"IsGet.Item_Hookshot"), hash(b"IsGet.Item_Longshot"));
    let state = |flags: &[(u32, u32)]| windmill.state(&Save::read(&save(flags, &[], &[])).unwrap());
    assert_eq!(state(&[(master, 1)]), State::Locked, "an adult with neither item");
    assert_eq!(state(&[(master, 1), (hook, 1)]), State::Available, "with the Hookshot");
    assert_eq!(state(&[(master, 1), (long, 1)]), State::Available, "with the Longshot");
    assert_eq!(state(&[(hook, 1)]), State::Locked, "a child with the Hookshot");
}

/// The chest on the windmill's lookout is reached with the Longshot alone (found in play): an adult with the Hookshot
/// only still has it locked.
#[test]
fn the_windmills_top_chest_needs_the_longshot() {
    let c = shipped();
    let (_, chest) = c.line("chest.kakariko_village.kakariko_windmill_top_chest").unwrap();
    let (master, hook, long) =
        (hash(b"IsGet.Weapon_Sword_Master"), hash(b"IsGet.Item_Hookshot"), hash(b"IsGet.Item_Longshot"));
    let state = |flags: &[(u32, u32)]| chest.state(&Save::read(&save(flags, &[], &[])).unwrap());
    assert_eq!(state(&[(master, 1)]), State::Locked, "an adult with neither item");
    assert_eq!(state(&[(master, 1), (hook, 1)]), State::Locked, "with the Hookshot only");
    assert_eq!(state(&[(master, 1), (long, 1)]), State::Available, "with the Longshot");
    assert_eq!(state(&[(long, 1)]), State::Locked, "a child with the Longshot");
}

/// A placement id [`test_placements`] gives a reference: `map:actor`'s rank-th.
fn placed(map_actor: &str, rank: u64) -> u64 {
    (u64::from(hash(map_actor.as_bytes())) << 16) + rank * 4
}

/// Goron City's grotto brings out one chest of two, by the order its signs are cut (the event flow): one line, done
/// whichever chest is open, and it takes the Hookshot or the Longshot.
#[test]
fn goron_citys_grotto_is_one_line_done_by_either_chest() {
    let c = shipped();
    assert!(c.line("chest.goron_city.goron_city_grotto_chest_1").is_none(), "one line for the two chests");
    let (_, grotto) = c.line("chest.goron_city.goron_city_grotto_chest_2").unwrap();
    let chest =
        |rank| hash(format!("IsTreasureBoxOpen.{}", placed("GoronCity_Adult:Obj_TBox_A_01_NoBake", rank)).as_bytes());
    let (master, hook, long) =
        (hash(b"IsGet.Weapon_Sword_Master"), hash(b"IsGet.Item_Hookshot"), hash(b"IsGet.Item_Longshot"));
    let state = |flags: &[(u32, u32)]| grotto.state(&Save::read(&save(flags, &[], &[])).unwrap());
    assert_eq!(state(&[(master, 1)]), State::Locked, "an adult with neither hookshot");
    assert_eq!(state(&[(master, 1), (hook, 1)]), State::Available, "with the Hookshot");
    assert_eq!(state(&[(master, 1), (long, 1)]), State::Available, "with the Longshot");
    assert_eq!(state(&[(chest(1), 1)]), State::Done, "the Green Rupee chest");
    assert_eq!(state(&[(chest(2), 1)]), State::Done, "the Purple Rupee chest");
}

/// Five rewards sit behind a rock bombs do not break (Obj_BrokenRock_A_02, seen in play): each of their ways needs the
/// hammer alone, and the trail's Skulltula stays locked with bombs and opens with the hammer.
#[test]
fn the_hammer_only_rocks_need_the_hammer() {
    let c = shipped();
    for id in [
        "skulltula.death_mountain_trail.falling_rocks_path",
        "skulltula.death_mountain_trail.boulder_above_dodongo_cavern",
        "chest.gerudo_valley.gerudo_valley_chest",
        "fairy.death_mountain_crater.gift_of_doubled_magic",
        "chest.death_mountain_crater.dinolfos_grotto_chest",
    ] {
        let (_, l) = c.line(id).unwrap();
        assert!(
            l.needs_text.iter().all(|way| way.iter().any(|req| req == &["bool IsGet.Item_Hammer 0"])),
            "{id}: {:?}",
            l.needs_text
        );
    }
    let (_, gs) = c.line("skulltula.death_mountain_trail.falling_rocks_path").unwrap();
    let (master, bombs, hammer) =
        (hash(b"IsGet.Weapon_Sword_Master"), hash(b"IsGet.Item_BombBag_Small"), hash(b"IsGet.Item_Hammer"));
    let state = |flags: &[(u32, u32)]| gs.state(&Save::read(&save(flags, &[], &[])).unwrap());
    assert_eq!(state(&[(master, 1), (bombs, 1)]), State::Locked, "bombs alone");
    assert_eq!(state(&[(master, 1), (hammer, 1)]), State::Available, "the hammer");
}

/// The marsh grotto's Gold Skulltula is tied to the crate the Stone of Agony finds: without the Stone it stays locked.
#[test]
fn the_marsh_grottos_skulltula_needs_the_stone_of_agony() {
    let c = shipped();
    let (_, gs) = c.line("skulltula.hyrule_field.southeast_marsh_grotto").unwrap();
    let (master, bombs, stone) =
        (hash(b"IsGet.Weapon_Sword_Master"), hash(b"IsGet.Item_BombBag_Small"), hash(b"IsGet.Item_AgonyStone"));
    let state = |flags: &[(u32, u32)]| gs.state(&Save::read(&save(flags, &[], &[])).unwrap());
    assert_eq!(state(&[(master, 1), (bombs, 1)]), State::Locked, "without the Stone");
    assert_eq!(state(&[(master, 1), (bombs, 1), (stone, 1)]), State::Available, "with it");
}

/// The Lost Woods' Skulltula near the theater is reached by the plant of the bean soil beside it (rank 1), not the
/// one by the bridge (rank 2).
#[test]
fn the_right_bean_soil_opens_the_lost_woods_skulltula() {
    let c = shipped();
    let (_, gs) = c.line("skulltula.lost_wood.bean_platform_near_the_theater").unwrap();
    let planted = |rank| {
        hash(format!("IsPlantedMagicBean_SmallFarm.{}", placed("LostWood_Adult:Obj_SmallFarm_A_01", rank)).as_bytes())
    };
    let master = hash(b"IsGet.Weapon_Sword_Master");
    let state = |flags: &[(u32, u32)]| gs.state(&Save::read(&save(flags, &[], &[])).unwrap());
    assert_eq!(state(&[(master, 1), (planted(2), 1)]), State::Locked, "the bridge's soil");
    assert_eq!(state(&[(master, 1), (planted(1), 1)]), State::Available, "its own soil");
}

/// The lab roof's Piece of Heart: with no bean planted, the Scarecrow Song's way takes the Longshot (the Hookshot does
/// not reach the scarecrow up there, seen in play); the bean planted by the lab is a way on its own.
#[test]
fn the_lab_roofs_scarecrow_way_takes_the_longshot() {
    let c = shipped();
    let (_, heart) = c.line("heart.lake_hylia.on_the_lab_roof").unwrap();
    let planted =
        hash(format!("IsPlantedMagicBean_SmallFarm.{}", placed("HyruleField_Adult:Obj_SmallFarm_A_01", 1)).as_bytes());
    let (master, song, hook, long) = (
        hash(b"IsGet.Weapon_Sword_Master"),
        hash(b"IsGet.Item_Melody_ScarecrowSong"),
        hash(b"IsGet.Item_Hookshot"),
        hash(b"IsGet.Item_Longshot"),
    );
    let state = |flags: &[(u32, u32)]| heart.state(&Save::read(&save(flags, &[], &[])).unwrap());
    assert_eq!(state(&[(master, 1), (song, 1), (hook, 1)]), State::Locked, "the song and the Hookshot");
    assert_eq!(state(&[(master, 1), (song, 1), (long, 1)]), State::Available, "the song and the Longshot");
    assert_eq!(state(&[(master, 1), (long, 1)]), State::Locked, "the Longshot without the song");
    assert_eq!(state(&[(master, 1), (planted, 1)]), State::Available, "the bean planted");
}
