use super::*;
use crate::ainb::jabu::serve;
use crate::ainb::model::{BODY, Model, tests::sample};
use crate::bin::{put_u16, put_u32, u16_at, u32_at};

const PACK: &str = "Pack/Actor/Npc_JabuJabu.pack.zs";
const TREE: &str = "AI/Npc_JabuJabu_DefaultActor.root.ainb";

/// Give a node an optional query and two named children in a synthetic tree.
fn branch(m: &mut Model, index: usize, query: Option<u32>, children: [(&str, u32); 2]) {
    let mut links = Vec::new();
    if let Some(q) = query {
        links.push(("Input", q));
    }
    links.extend(children);
    let mut body = m.nodes[index].body[..BODY].to_vec();
    body[0x90] = u8::from(query.is_some());
    body[0x94] = 2;
    body[0x95] = body[0x90];
    body.resize(BODY + 4 * links.len(), 0);
    m.nodes[index].nlinks = links.len();
    for (i, (label, target)) in links.into_iter().enumerate() {
        let offset = body.len() as u32;
        put_u32(&mut body, BODY + 4 * i, offset);
        body.extend(target.to_le_bytes());
        body.extend(m.string(label).to_le_bytes());
    }
    m.nodes[index].body = body;
}

fn head() -> Model {
    let mut m = sample(&[
        "SelectorGenericFrameCounter",
        "",
        "",
        "QueryLogicGetBool",
        "Open",
        "Closed",
        "OneshotDoNothing",
        "ExecuteLODHoldDisableCounter",
        "OneshotDoNothing",
    ]);
    let count = m.string("CountFrames");
    put_u32(&mut m.imm[2], 0, count);
    put_u32(&mut m.imm[2], 8, 4.0f32.to_bits());
    // The no-op takes a bool. The hold takes no parameters.
    let every = m.string("ExecuteEveryFrame");
    m.imm[1].resize(12, 0);
    put_u32(&mut m.imm[1], 0, every);
    put_u32(&mut m.nodes[6].body, 12, 1);
    branch(&mut m, 0, None, [("NotFinish", 1), ("Finish", 2)]);
    for (i, no) in [(1, 6), (2, 5)] {
        put_u16(&mut m.nodes[i].rec, 0, 7);
        branch(&mut m, i, Some(3), [("True", 4), ("False", no)]);
    }
    m
}

fn pack(m: &Model) -> Vec<u8> {
    sarc::build(&[(TREE, &m.write().unwrap()), ("Other", b"keep")]).unwrap()
}

fn open(rom: &MemRom, source: Option<&Path>) -> Option<Vec<u8>> {
    let path = serve(rom, Path::new("/g/modcache"), source)?;
    rom.host(&path, true)
}

#[test]
fn jabu_stays_active_only_while_waiting_for_the_initial_head_pose() {
    let mut rom = MemRom::default();
    let mut m = head();
    rom.game.insert(PACK.into(), pack(&m));
    let served = open(&rom, None);
    let bytes = served.as_ref().unwrap_or(&rom.game[PACK]);
    assert_eq!(bytes.len(), rom.game[PACK].len(), "the game can keep its resource size table");
    let tree = sarc::find(bytes, TREE.as_bytes()).unwrap()[0];
    let class = m.nodes[7].rec[8..16].to_vec();
    m.nodes[6].rec[8..16].copy_from_slice(&class);
    m.nodes[6].body = m.nodes[7].body.clone();
    assert_eq!(Model::read(tree).unwrap().nodes[6].rec[8..16], class, "the pending branch must hold LOD");
    assert_eq!(tree, m.write().unwrap(), "both mouth choices and the original timer stay intact");
    assert_eq!(sarc::find(bytes, b"Other").unwrap()[0], b"keep");
}

#[test]
fn jabu_only_copies_a_hold_without_bindings() {
    let mut rom = MemRom::default();
    let mut m = head();
    let hold = m.nodes[7].clone();
    // A hold with a parameter belongs to its own branch.
    put_u32(&mut m.nodes[7].body, 12, 1);
    rom.game.insert(PACK.into(), pack(&m));
    assert_eq!(open(&rom, None), None);

    // A compatible hold later in the tree still works.
    m.append(&hold.rec, &hold.body, 0).unwrap();
    rom.game.insert(PACK.into(), pack(&m));
    m.nodes[6].rec[8..16].copy_from_slice(&hold.rec[8..16]);
    m.nodes[6].body = hold.body;
    assert_eq!(open(&rom, None), Some(pack(&m)));
}

#[test]
fn jabu_leaves_a_shared_action_and_a_mods_tree_alone() {
    let mut rom = MemRom::default();
    let mut m = head();
    branch(&mut m, 8, None, [("Also", 6), ("Other", 5)]);
    rom.game.insert(PACK.into(), pack(&m));
    assert_eq!(open(&rom, None), None);

    rom.game.insert(PACK.into(), pack(&head()));
    let mut custom = head();
    custom.nodes[4].rec[0x30] = 1;
    rom.put("/mods/custom", &pack(&custom));
    assert_eq!(open(&rom, Some(Path::new("/mods/custom"))), None);
}

#[test]
fn jabu_preserves_a_pack_with_overlapping_members() {
    let mut rom = MemRom::default();
    let original = pack(&head());
    let tree = sarc::find(&original, TREE.as_bytes()).unwrap()[0];
    let held = crate::ainb::jabu::hold_until_ready(tree).unwrap();
    let changed = tree.iter().zip(&held).position(|(before, after)| before != after).unwrap();
    let data = u32_at(&original, 12).unwrap() as usize;
    let offset = u32::try_from(tree.as_ptr().addr() - original.as_ptr().addr() - data + changed).unwrap();
    let sfat = usize::from(u16_at(&original, 4).unwrap());
    let nodes = sfat + usize::from(u16_at(&original, sfat + 4).unwrap());
    let other = sarc::members(&original).unwrap().iter().position(|member| member.name == b"Other").unwrap();
    let mut custom = original.clone();
    put_u32(&mut custom, nodes + other * 16 + 8, offset);
    put_u32(&mut custom, nodes + other * 16 + 12, offset + 1);
    assert_eq!(sarc::find(&custom, b"Other").unwrap(), [&tree[changed..changed + 1]]);

    rom.game.insert(PACK.into(), original);
    rom.put("/mods/custom", &custom);
    assert_eq!(open(&rom, Some(Path::new("/mods/custom"))), None);
}

#[test]
fn jabu_preserves_a_tree_changed_by_ips() {
    let mut rom = MemRom::default();
    let mut m = head();
    let original = pack(&m);
    m.imm[1][8] = 1;
    let edited = pack(&m);
    let at = original.iter().zip(&edited).position(|(old, new)| old != new).unwrap();
    let offset = u32::try_from(at).unwrap().to_be_bytes();
    let ips = [&b"PATCH"[..], &offset[1..], &[0, 1, edited[at]], b"EOF"].concat();
    rom.game.insert(PACK.into(), original);
    let parts = Parts { ext: vec![ext(&rom, 1, PACK, ExtKind::Ips, &ips)], ..Parts::default() };
    let layers = Layers::new();
    let mut b = layers.builder();
    merge(&mut b, &parts, &rom, Path::new("/g/modcache"), &name);
    b.publish();
    let selected = layers.resolve(PACK).unwrap();
    assert_eq!(rom.host(&selected, true), Some(edited));
    assert_eq!(open(&rom, Some(&selected)), None);
}

#[test]
fn jabu_actor_pack_copies_can_edit_the_original_action() {
    let mut rom = MemRom::default();
    rom.game.insert(
        PACK.into(),
        sarc::build(&[
            ("Actor/Npc_JabuJabu.engine__actor__ActorParam.bgyml", &byml(&[])),
            (TREE, &head().write().unwrap()),
        ])
        .unwrap(),
    );
    rom.put(
        "/g/stage/trees/head.json",
        format!(
            r#"{{"tree": 1, "name": "New", "from": "{TREE}",
                "patch": [{{"op": "param", "node": 6, "name": "ExecuteEveryFrame", "value": true}}]}}"#
        )
        .as_bytes(),
    );
    let spec = "longshot content pack 1\nname Obj_N\nfrom Npc_JabuJabu\ntree t trees/head.json AI/New.ainb\n";
    let (_, served) = stage_pack(&rom, spec, &[]);
    let bytes = served[0].as_ref().expect("the actor's edited tree is accepted");
    let tree = sarc::find(bytes, b"AI/New.ainb").unwrap()[0];
    assert_eq!(Model::read(tree).unwrap().imm[1][8], 1);
}

#[test]
fn jabu_replaces_an_incomplete_cached_pack() {
    let mut rom = MemRom::default();
    rom.game.insert(PACK.into(), pack(&head()));
    let path = serve(&rom, Path::new("/g/modcache"), None).unwrap();
    let expected = rom.host(&path, true);
    rom.host.borrow_mut().get_mut(&path).unwrap().truncate(8);
    assert_eq!(open(&rom, None), expected);
    assert_eq!(rom.writes.get(), 2);
    assert_eq!(open(&rom, None), expected);
    assert_eq!(rom.writes.get(), 2);
}

#[test]
fn jabu_uses_the_current_layer_on_each_open_and_preserves_other_members() {
    let mut rom = MemRom::default();
    rom.game.insert(PACK.into(), pack(&head()));
    let base = open(&rom, None).unwrap();
    let layers = Layers::new();
    let mut b = layers.builder();
    let copy = Path::new("/mods/1/romfs/Jabu.pack.zs");
    let mut custom = pack(&head());
    let other = sarc::find(&custom, b"Other").unwrap()[0];
    let at = other.as_ptr().addr() - custom.as_ptr().addr();
    custom[at..at + 4].copy_from_slice(b"edit");
    rom.put(copy.to_str().unwrap(), &custom);
    b.add(&layers::key(PACK), copy, PACK, 1, 1, false, 1);
    b.publish();
    let read = || open(&rom, layers.resolve(PACK).as_deref());
    let corrected = read().unwrap();
    assert_eq!(sarc::find(&corrected, b"Other").unwrap(), [b"edit"]);
    assert_eq!(sarc::find(&corrected, TREE.as_bytes()), sarc::find(&base, TREE.as_bytes()));
    let mut edited = head();
    edited.nodes[4].rec[0x30] = 1;
    rom.put(copy.to_str().unwrap(), &pack(&edited));
    assert_eq!(read(), None, "the mod now supplies its own tree");
    rom.host.borrow_mut().remove(copy);
    assert_eq!(read(), None, "a missing layer must not bring back a removed file");
    layers.enable_rebuilds();
    let mut b = layers.rebuild().unwrap();
    b.drop_gone(|p| p == copy);
    b.publish();
    assert_eq!(read(), Some(base));
}

/// What another pack of a mod's changes goes into Jabu-Jabu's pack at the start, and the correction into that at the open.
#[test]
fn jabu_corrects_the_pack_a_whole_packs_change_went_into() {
    const OTHER: &str = "Pack/Actor/Other.pack.zs";
    let mut rom = MemRom::default();
    let tree = head().write().unwrap();
    let game = sarc::build(&[(TREE, &tree), ("Shared", b"S0")]).unwrap();
    rom.game.insert(PACK.into(), game.clone());
    rom.game.insert(OTHER.into(), game);
    let mut custom = head();
    custom.nodes[4].rec[0x30] = 1;
    let custom = custom.write().unwrap();
    // (a mod's own tree is left as it is, from whichever pack it came)
    for (tree, shared, corrected) in [(&tree, b"S1", true), (&custom, b"S0", false)] {
        rom.put("/mods/1/Other.pack.zs", &sarc::build(&[(TREE, tree), ("Shared", shared)]).unwrap());
        let layers = Layers::new();
        let mut b = layers.builder();
        b.add(&layers::key(OTHER), Path::new("/mods/1/Other.pack.zs"), OTHER, 1, 1, false, 1);
        merge(&mut b, &Parts::default(), &rom, Path::new("/g/modcache"), &name);
        b.publish();
        let made = layers.resolve(PACK).expect("the change went into Jabu-Jabu's pack");
        let bytes = rom.host(&made, true).unwrap();
        assert_eq!(sarc::find(&bytes, TREE.as_bytes()).unwrap(), [&tree[..]]);
        let opened = open(&rom, Some(&made));
        assert_eq!(opened.is_some(), corrected);
        if let Some(opened) = opened {
            assert_eq!(sarc::find(&opened, b"Shared").unwrap(), [b"S1"]);
            let held = crate::ainb::jabu::hold_until_ready(tree).unwrap();
            assert_eq!(sarc::find(&opened, TREE.as_bytes()).unwrap(), [&held[..]]);
        }
    }
}

#[test]
fn jabu_logs_a_game_fix_only_on_open() {
    host_sys::fake::reset();
    let mut rom = MemRom::default();
    rom.game.insert(PACK.into(), pack(&head()));
    let layers = Layers::new();
    let mut b = layers.builder();
    let merged = merge(&mut b, &Parts::default(), &rom, Path::new("/g/modcache"), &name);
    assert_eq!(merged, Merged::default());
    assert!(b.table().is_empty());
    assert_eq!(rom.writes.get(), 0);
    assert!(open(&rom, None).is_some());
    let lines = host_sys::fake::log_lines();
    assert!(lines.iter().any(|(_, l)| l.contains("game fix: Jabu-Jabu")), "{lines:?}");
    assert!(!lines.iter().any(|(_, l)| l.contains("mods: merged files") || l.contains("made of the mods")));
}

#[test]
fn jabu_falls_back_to_the_resolved_source_when_the_cache_write_fails() {
    let mut rom = MemRom::default();
    rom.game.insert(PACK.into(), pack(&head()));
    rom.fail_write.set(true);
    assert_eq!(open(&rom, None), None);
    rom.fail_write.set(false);
    assert!(open(&rom, None).is_some());
}

#[test]
fn jabu_reuses_the_winning_writers_pack_after_a_failed_rename() {
    let mut rom = MemRom::default();
    rom.game.insert(PACK.into(), pack(&head()));
    rom.lost_race.set(true);
    let selected = open(&rom, None).expect("the other process published the corrected pack");
    assert_ne!(selected, rom.game[PACK]);
    assert_eq!(open(&rom, None), Some(selected));
    assert_eq!(rom.writes.get(), 1);
}
