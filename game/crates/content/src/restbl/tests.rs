//! The size table read, changed and written; and the fit over a made-up game and mods.

use std::cell::RefCell;
use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};

use super::*;
use crate::layers::Layers;

/// A decoded RESTBL of hashed entries (sorted here) and named ones, with a name field of `name_len` bytes.
pub(crate) fn table(hashed: &[(&str, u32)], named: &[(&str, u32)], name_len: u32) -> Vec<u8> {
    let mut h: Vec<(u32, u32)> = hashed.iter().map(|&(k, s)| (crc32(k), s)).collect();
    h.sort_unstable();
    let mut out = b"RESTBL".to_vec();
    for v in [1, name_len, h.len() as u32, named.len() as u32] {
        out.extend_from_slice(&u32::to_le_bytes(v));
    }
    for (hash, size) in h {
        out.extend_from_slice(&hash.to_le_bytes());
        out.extend_from_slice(&size.to_le_bytes());
    }
    for &(k, size) in named {
        let mut field = k.as_bytes().to_vec();
        field.resize(name_len as usize, 0);
        out.extend_from_slice(&field);
        out.extend_from_slice(&size.to_le_bytes());
    }
    out
}

/// The game's RomFS, the mods' files and the cache, in memory. A `.zs` file is kept decoded: its bytes are what it
/// decodes to.
#[derive(Default)]
pub(crate) struct FakeSizes {
    /// The game's table's path.
    pub table: Option<String>,
    /// The game's files by their RomFS spelling.
    pub game: HashMap<String, Vec<u8>>,
    /// The mods' files.
    pub host: HashMap<PathBuf, Vec<u8>>,
    /// The prompts' font entry, or none (the entry as it is).
    pub font: Option<u32>,
    /// What was written.
    pub written: RefCell<Vec<(PathBuf, Vec<u8>)>>,
    /// RomFS paths whose file is present but does not decode (`game_zs` is `None`: no content size, a dictionary
    /// the game has not, past the read limit).
    pub undecoded_game: HashSet<String>,
    /// Host paths whose file is present but does not decode.
    pub undecoded_host: HashSet<PathBuf>,
}

impl SizeHost for FakeSizes {
    fn game_table(&self) -> Option<String> {
        self.table.clone()
    }
    fn game_zs(&self, rel: &str) -> Option<Vec<u8>> {
        if self.undecoded_game.iter().any(|k| k.eq_ignore_ascii_case(rel)) {
            return None;
        }
        self.game.get(rel).cloned()
    }
    fn game_file(&self, rel: &str) -> Option<(String, u64)> {
        self.game.iter().find(|(k, _)| k.eq_ignore_ascii_case(rel)).map(|(k, v)| (k.clone(), v.len() as u64))
    }
    fn game_zs_size(&self, rel: &str) -> u64 {
        self.game.get(rel).map_or(0, |v| v.len() as u64)
    }
    fn host_zs(&self, path: &Path) -> Option<Vec<u8>> {
        if self.undecoded_host.contains(path) {
            return None;
        }
        self.host.get(path).cloned()
    }
    fn host_zs_size(&self, path: &Path) -> u64 {
        self.host.get(path).map_or(0, |v| v.len() as u64)
    }
    fn host_size(&self, path: &Path) -> Option<u64> {
        self.host.get(path).map(|v| v.len() as u64)
    }
    fn prompts_font_entry(&self, entry: u32) -> u32 {
        self.font.unwrap_or(entry)
    }
    fn write_zs(&self, path: &Path, data: &[u8]) -> bool {
        self.written.borrow_mut().push((path.to_owned(), data.to_vec()));
        true
    }
}

pub(crate) const GAME_TABLE: &str = "System/Resource/ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs";

#[test]
fn the_crc_is_ieee() {
    assert_eq!(crc32("123456789"), 0xCBF4_3926);
}

#[test]
fn keys_drop_zs_and_mc() {
    assert_eq!(key("UI/A.bntx.zs"), "UI/A.bntx");
    assert_eq!(key("Shader/B.bfsha.mc"), "Shader/B.bfsha");
    assert_eq!(key("Sound/C.bars"), "Sound/C.bars");
    assert!(is_size_table("system/resource/resourcesizetable.product.111.rsizetable.zs"));
    assert!(!is_size_table("system/resource/other.rsizetable.zs"));
}

#[test]
fn reads_and_writes_a_table_as_it_was() {
    let bytes = table(&[("A/b.bfres", 10), ("C/d.byml", 20)], &[("E/f.bars", 30)], 160);
    let t = Restbl::parse(&bytes).unwrap();
    assert_eq!(t.len(), 3);
    assert_eq!(t.get("A/b.bfres"), Some(10));
    assert_eq!(t.get("E/f.bars"), Some(30), "a named entry");
    assert_eq!(t.get("X/y"), None);
    assert_eq!(t.to_bytes(), bytes);
}

#[test]
fn refuses_what_is_not_a_table() {
    assert_eq!(Restbl::parse(b"RESTB"), Err(RestblError::NotATable));
    assert_eq!(Restbl::parse(&[0u8; 30]), Err(RestblError::NotATable));
    let mut bad = table(&[("A", 1)], &[], 160);
    bad.push(0);
    assert_eq!(Restbl::parse(&bad), Err(RestblError::BadLength));
    let zero = table(&[], &[], 0);
    assert_eq!(Restbl::parse(&zero), Err(RestblError::BadNameLength(0)));
    assert_eq!(RestblError::BadLength.code(), "restbl.bad_length");
}

#[test]
fn raises_never_lowers_and_keeps_the_hashes_sorted() {
    let mut t = Restbl::parse(&table(&[("A", 100)], &[("N", 5)], 160)).unwrap();
    assert!(!t.raise("A", 50), "never lowered");
    assert!(t.raise("A", 200));
    assert!(t.raise("N", 6), "the named entry");
    for k in ["Z", "B", "M"] {
        assert!(t.raise(k, 1), "{k} added");
    }
    assert_eq!((t.get("A"), t.get("N"), t.get("Z")), (Some(200), Some(6), Some(1)));
    let back = Restbl::parse(&t.to_bytes()).unwrap();
    assert!(back.hashed.windows(2).all(|w| w[0].0 < w[1].0), "sorted by hash");
    assert_eq!(back.named.len(), 1, "the named entry stays named");
}

#[test]
fn merges_only_what_a_mod_raises_over_the_game() {
    let base = Restbl::parse(&table(&[("A", 100), ("B", 100)], &[("N", 10)], 160)).unwrap();
    let mut out = base.clone();
    out.raise("B", 300); // (another mod's raise, already in)
    let shipped = Restbl::parse(&table(&[("A", 150), ("B", 200), ("C", 50)], &[("N", 20), ("M", 7)], 160)).unwrap();
    // (A raised, B's 200 under the 300 already there, C added; N raised, M added)
    assert_eq!(out.merge(&base, &shipped, &mut 0), 4);
    assert_eq!((out.get("A"), out.get("B"), out.get("C")), (Some(150), Some(300), Some(50)));
    assert_eq!((out.get("N"), out.get("M")), (Some(20), Some(7)));
    // (a table of another name length gives its hashed entries alone)
    let other = Restbl::parse(&table(&[("D", 9)], &[("O", 9)], 64)).unwrap();
    assert_eq!(out.merge(&base, &other, &mut 0), 1);
    assert_eq!(out.get("O"), None);
}

#[test]
fn a_mods_entry_is_held_to_the_bound() {
    let base = Restbl::parse(&table(&[("A", 100)], &[("N", 10)], 160)).unwrap();
    let mut out = base.clone();
    let shipped = Restbl::parse(&table(&[("A", 0xFFFF_FFF0)], &[("N", 0xFFFF_FFF0)], 160)).unwrap();
    let mut clamped = 0;
    assert_eq!(out.merge(&base, &shipped, &mut clamped), 2);
    assert_eq!((out.get("A"), out.get("N"), clamped), (Some(MOD_ENTRY_MAX), Some(MOD_ENTRY_MAX), 2));
}

#[test]
fn estimates_and_growth() {
    // (bfres: 10.7 times its size and 8 KiB, rounded up to 4 KiB)
    assert_eq!(estimate("Model/A.bfres", 100), 12288);
    assert_eq!(estimate("Sound/A.bwav", 100), 0, "streamed: never listed");
    assert_eq!(estimate("x.unknown", 0), 8192, "1.5 times nothing, and 8 KiB");
    assert_eq!(estimate("x.child.bake_ao.extm", 4096), 12288, "the last extension");
    assert_eq!(estimate("Model/A.bfres", u64::MAX), ENTRY_MAX);
    // (in proportion, at least the growth itself, rounded up to 32)
    assert_eq!(grow("A.bfres", 3000, 1000, 2000), 6016);
    assert_eq!(grow("A.bfres", 1000, 1000, 1100), 1120, "the growth: 1000 + 100");
    // (a BYML file: at least 8 bytes a byte grown and 4 KiB on top)
    assert_eq!(grow("A.bgyml", 1000, 1000, 1100), 5920, "1000 + 8 * 100 + 4096");
    assert_eq!(grow("A.byml", 1000, 1000, 1100), 5920);
    assert_eq!(grow("A.bgyml", 100_000, 1000, 2000), 200_000, "in proportion, when that is more");
    assert_eq!(grow("A.bfres", 3000, 1000, 900), 3000, "never lowered");
    assert_eq!(grow("A.bfres", 100, 0, 100), 12288, "no size known: the estimate");
}

/// A layers table of mods' files: (rel, host, layer, bytes) each, the host files given to the fake.
fn layered(host: &mut FakeSizes, files: &[(&str, &str, usize, Vec<u8>)]) -> crate::layers::Table {
    let layers = Box::new(Layers::new());
    let mut b = layers.builder();
    for (rel, path, layer, bytes) in files {
        host.host.insert(PathBuf::from(path), bytes.clone());
        b.add(&crate::layers::key(rel), Path::new(path), rel, bytes.len() as u64, 0, false, *layer);
    }
    b.table().clone()
}

fn game(host: &mut FakeSizes, entries: &[(&str, u32)]) {
    host.table = Some(GAME_TABLE.to_owned());
    host.game.insert(GAME_TABLE.to_owned(), table(entries, &[], 160));
}

#[test]
fn a_grown_file_and_an_added_one_get_their_entries() {
    let mut h = FakeSizes::default();
    game(&mut h, &[("Model/A.bfres", 3000), ("Model/B.bfres", 900)]);
    h.game.insert("Model/A.bfres.zs".into(), vec![0; 1000]);
    h.game.insert("Model/B.bfres.zs".into(), vec![0; 800]);
    let t = layered(
        &mut h,
        &[
            ("Model/A.bfres.zs", "/m0/romfs/Model/A.bfres.zs", 0, vec![0; 2000]),
            ("model/b.bfres.zs", "/m0/romfs/model/b.bfres.zs", 0, vec![0; 700]),
            ("Model/New.bfres.zs", "/m1/romfs/Model/New.bfres.zs", 1, vec![0; 100]),
        ],
    );
    let fit = fit(&t, &h).unwrap().unwrap();
    assert_eq!((fit.merged, fit.raised, fit.estimated), (0, 2, 1), "B shrank: its entry stays");
    let out = Restbl::parse(&fit.table.unwrap()).unwrap();
    assert_eq!(out.get("Model/A.bfres"), Some(6016));
    assert_eq!(out.get("Model/B.bfres"), Some(900));
    assert_eq!(out.get("model/b.bfres"), None, "the game's case, not the mod's");
    assert_eq!(out.get("Model/New.bfres"), Some(12288));
}

#[test]
fn a_file_in_another_case_raises_the_games_entry() {
    let mut h = FakeSizes::default();
    game(&mut h, &[("UI/Tex/A.bntx", 1000)]);
    h.game.insert("UI/Tex/A.bntx.zs".into(), vec![0; 500]);
    let t = layered(&mut h, &[("ui/tex/a.bntx.zs", "/m0/romfs/ui/tex/a.bntx.zs", 0, vec![0; 1000])]);
    let out = Restbl::parse(&fit(&t, &h).unwrap().unwrap().table.unwrap()).unwrap();
    assert_eq!(out.get("UI/Tex/A.bntx"), Some(2016));
}

#[test]
fn a_game_file_with_no_entry_is_left_alone() {
    let mut h = FakeSizes::default();
    game(&mut h, &[]);
    h.game.insert("Sound/Stream/A.bwav".into(), vec![0; 10]);
    let t = layered(&mut h, &[("Sound/Stream/A.bwav", "/m0/romfs/Sound/Stream/A.bwav", 0, vec![0; 99])]);
    let fit = fit(&t, &h).unwrap().unwrap();
    assert_eq!(fit.table, None, "the game's table fits as it is");
}

#[test]
fn the_mods_tables_merge_and_another_versions_gives_its_own_files() {
    let mut h = FakeSizes::default();
    game(&mut h, &[("Sound/A.bars", 4000)]);
    let t = layered(
        &mut h,
        &[
            (GAME_TABLE, "/m0/romfs/sizes.zs", 0, table(&[("Sound/A.bars", 5000), ("Pack/P.pack", 70)], &[], 160)),
            (GAME_TABLE, "/m1/romfs/sizes.zs", 1, table(&[("Sound/A.bars", 4500), ("Pack/Q.pack", 80)], &[], 160)),
            (
                "System/Resource/ResourceSizeTable.Product.100.rsizetable.zs",
                "/m2/romfs/old.zs",
                2,
                table(&[("Model/M.bfres", 777), ("Model/Other.bfres", 999)], &[], 160),
            ),
            ("Model/M.bfres.zs", "/m2/romfs/Model/M.bfres.zs", 2, vec![0; 10]),
            ("Model/Other.bfres.zs", "/m3/romfs/Model/Other.bfres.zs", 3, vec![0; 10]),
        ],
    );
    let fit = fit(&t, &h).unwrap().unwrap();
    assert_eq!(fit.tables, 3, "each layer's copy of the game's table, and the old one");
    let out = Restbl::parse(&fit.table.unwrap()).unwrap();
    assert_eq!(out.get("Sound/A.bars"), Some(5000), "the larger of the two mods'");
    assert_eq!((out.get("Pack/P.pack"), out.get("Pack/Q.pack")), (Some(70), Some(80)));
    assert_eq!(out.get("Model/M.bfres"), Some(777), "the old table's entry for its own mod's file");
    assert_eq!(out.get("Model/Other.bfres"), Some(estimate("Model/Other.bfres", 10)), "not another mod's: estimated");
}

#[test]
fn a_table_that_is_not_one_is_left_out() {
    host_sys::fake::reset();
    let mut h = FakeSizes::default();
    game(&mut h, &[]);
    let t = layered(&mut h, &[(GAME_TABLE, "/m0/romfs/sizes.zs", 0, b"not a table".to_vec())]);
    let fit = fit(&t, &h).unwrap().unwrap();
    assert_eq!((fit.tables, fit.table), (0, None));
    assert!(host_sys::fake::log_lines().iter().any(|(_, l)| l.contains("is not a resource size table")));
}

#[test]
fn the_prompts_font_entry_is_raised_first() {
    let mut h = FakeSizes::default();
    game(&mut h, &[(key(PROMPTS_FONT), 100)]);
    h.font = Some(500);
    let t = layered(&mut h, &[("Model/New.bfres.zs", "/m0/romfs/Model/New.bfres.zs", 0, vec![0; 1])]);
    let out = Restbl::parse(&fit(&t, &h).unwrap().unwrap().table.unwrap()).unwrap();
    assert_eq!(out.get(key(PROMPTS_FONT)), Some(500));
}

#[test]
fn nothing_to_fit_and_no_game_table() {
    let mut h = FakeSizes::default();
    let empty = layered(&mut h, &[]);
    assert_eq!(fit(&empty, &h), Ok(None));
    let t = layered(&mut h, &[("A.bfres.zs", "/m0/A.bfres.zs", 0, vec![0; 1])]);
    assert_eq!(fit(&t, &h), Err(FitError::NoGameTable));
    h.table = Some(GAME_TABLE.to_owned());
    assert_eq!(fit(&t, &h), Err(FitError::GameTableUnread(GAME_TABLE.to_owned())));
}

#[test]
fn a_new_files_crc_clash_with_a_game_entry_gets_a_named_entry() {
    let mut t = Restbl { version: 1, name_len: 160, hashed: vec![(crc32("a/x.bin"), 100)], named: Vec::new() };
    assert!(t.has_hash_of("a/x.bin"));
    assert!(t.raise_named("b/y.bin", 50));
    assert_eq!(t.get("b/y.bin"), Some(50));
    assert_eq!(t.get("a/x.bin"), Some(100), "the other file's entry is left");
    assert!(!t.raise_named("b/y.bin", 40));
}

/// A pack a mod serves, and the directory its members live in. Made up: no game data.
const PACK: &str = "Pack/Actor/Made_Up_A.pack.zs";
const IN_PACK: &str = "Component/Test/";

fn in_pack(name: &str) -> String {
    format!("{IN_PACK}{name}")
}

/// `data` as a zstd frame of raw blocks with its content size in the header (the host writer's form).
fn raw_frame(data: &[u8]) -> Vec<u8> {
    let mut out = vec![0x28, 0xB5, 0x2F, 0xFD, 0x80, 7 << 3];
    out.extend_from_slice(&(data.len() as u32).to_le_bytes());
    let mut at = 0;
    loop {
        let k = (data.len() - at).min(131_072);
        let last = at + k == data.len();
        let bh = (k << 3) | usize::from(last);
        out.extend_from_slice(&(bh as u32).to_le_bytes()[..3]);
        out.extend_from_slice(&data[at..at + k]);
        if last {
            break;
        }
        at += k;
    }
    out
}

fn archive(files: &[(&str, &[u8])]) -> Vec<u8> {
    crate::sarc::build(files).expect("a made-up archive")
}

fn zeros(n: usize) -> Vec<u8> {
    vec![0; n]
}

/// The game's table and both copies of one pack: `orig` the game's members, `now` the mod's.
fn pack_host(
    entries: &[(&str, u32)],
    orig: &[(&str, &[u8])],
    now: &[(&str, &[u8])],
) -> (FakeSizes, crate::layers::Table) {
    let mut h = FakeSizes::default();
    game(&mut h, entries);
    h.game.insert(PACK.to_owned(), archive(orig));
    let t = layered(&mut h, &[(PACK, "/m0/pack.zs", 0, archive(now))]);
    (h, t)
}

fn fitted(h: &FakeSizes, t: &crate::layers::Table) -> Restbl {
    let fit = fit(t, h).unwrap().unwrap();
    Restbl::parse(fit.table.as_deref().expect("a grown pack member is served a table")).unwrap()
}

#[test]
fn a_grown_pack_member_is_raised_and_the_others_are_not() {
    host_sys::fake::reset();
    // (the sizes of the old check: a member that grew, one the same, one smaller, one the table does not list,
    // a .zs member sized by its frame, one whose entry is already larger than the growth, one new to the pack,
    // a BYML file grown by list elements, an .ainb grown in proportion)
    let grown = in_pack("Grown.bgyml");
    let same = in_pack("Same.bgyml");
    let shrunk = in_pack("Shrunk.bgyml");
    let streamed = in_pack("Streamed.bgyml");
    let packed = in_pack("Packed.bgyml");
    let packed_zs = in_pack("Packed.bgyml.zs");
    let bigger = in_pack("Bigger.bgyml");
    let new = in_pack("New.bgyml");
    let lists = in_pack("Lists.bgyml");
    let logic = in_pack("Logic.ainb");
    let (old_grown, now_grown) = (zeros(152), zeros(304));
    let (old_same, now_same) = (zeros(50), zeros(50));
    let (old_shrunk, now_shrunk) = (zeros(200), zeros(100));
    let (old_stream, now_stream) = (zeros(10), zeros(4000));
    let (old_packed, now_packed) = (raw_frame(&zeros(100)), raw_frame(&zeros(400)));
    let (old_bigger, now_bigger) = (zeros(100), zeros(110));
    let now_new = zeros(100);
    let (old_lists, now_lists) = (zeros(15_000), zeros(56_000));
    let (old_logic, now_logic) = (zeros(20_000), zeros(30_000));
    let mut h = FakeSizes::default();
    game(
        &mut h,
        &[
            (&grown, 5352),
            (&same, 5400),
            (&shrunk, 5500),
            (&packed, 5600),
            (&bigger, 6000),
            (&lists, 34_000),
            (&logic, 20_400),
        ],
    );
    h.game.insert(
        PACK.to_owned(),
        archive(&[
            (&grown, &old_grown),
            (&same, &old_same),
            (&shrunk, &old_shrunk),
            (&streamed, &old_stream),
            (&packed_zs, &old_packed),
            (&bigger, &old_bigger),
            (&lists, &old_lists),
            (&logic, &old_logic),
        ]),
    );
    let shipped = table(&[(&bigger, 20_000)], &[], 160);
    let t = layered(
        &mut h,
        &[
            (GAME_TABLE, "/m0/sizes.zs", 0, shipped),
            (
                PACK,
                "/m0/pack.zs",
                0,
                archive(&[
                    (&grown, &now_grown),
                    (&same, &now_same),
                    (&shrunk, &now_shrunk),
                    (&streamed, &now_stream),
                    (&packed_zs, &now_packed),
                    (&bigger, &now_bigger),
                    (&new, &now_new),
                    (&lists, &now_lists),
                    (&logic, &now_logic),
                ]),
            ),
        ],
    );
    let out = fitted(&h, &t);
    let want_grown = grow(&grown, 5352, 152, 304);
    assert_eq!(out.get(&grown), Some(want_grown), "a grown member takes the growth of a grown file");
    assert_eq!(out.get(&same), Some(5400), "unchanged");
    assert_eq!(out.get(&shrunk), Some(5500), "smaller: its entry fits");
    assert_eq!(out.get(&streamed), None, "the game sizes it without the table");
    assert_eq!(out.get(&packed), Some(grow(&packed, 5600, 100, 400)), "a .zs member, by its frame");
    assert_eq!(out.get(&bigger), Some(20_000), "an entry already larger than the growth stays");
    assert_eq!(out.get(&new), Some(estimate(&new, 100)), "new to the game's pack: an estimate");
    let lists_entry = out.get(&lists).unwrap();
    assert_eq!(lists_entry, grow(&lists, 34_000, 15_000, 56_000));
    // (the BYML floor, 8 bytes a byte grown plus the slack, is far past the proportion, 34,000 * 56,000 / 15,000)
    assert!(
        lists_entry >= 34_000 + 8 * 41_000 + 4096,
        "a BYML member grown by list elements is past the proportion: {lists_entry}"
    );
    assert_eq!(out.get(&logic), Some(grow(&logic, 20_400, 20_000, 30_000)), "an .ainb stays in proportion");
    let lines = host_sys::fake::log_lines();
    let noted = |key: &str, was: u32, now: u32| {
        let line = format!("mods: resource size table: {key} in {PACK} (/m0/pack.zs): entry {was} -> {now}");
        lines.iter().any(|(_, l)| l == &line)
    };
    assert!(noted(&grown, 5352, want_grown));
    assert!(noted(&packed, 5600, grow(&packed, 5600, 100, 400)));
    assert!(noted(&new, 0, estimate(&new, 100)));
    assert!(noted(&lists, 34_000, lists_entry));
    assert!(noted(&logic, 20_400, grow(&logic, 20_400, 20_000, 30_000)));
    assert_eq!(lines.iter().filter(|(_, l)| l.contains(" in Pack/Actor/")).count(), 5, "the five that moved, named");
}

#[test]
fn a_pack_the_game_lacks_estimates_every_member() {
    let mut h = FakeSizes::default();
    let grown = in_pack("Grown.bgyml");
    let new = in_pack("New.bgyml");
    game(&mut h, &[(&grown, 5352)]);
    let now_grown = zeros(304);
    let now_new = zeros(100);
    let t = layered(&mut h, &[(PACK, "/m0/pack.zs", 0, archive(&[(&grown, &now_grown), (&new, &now_new)]))]);
    let out = fitted(&h, &t);
    assert_eq!(out.get(&grown), Some(estimate(&grown, 304).max(5352)), "never under the game's entry");
    assert_eq!(out.get(&new), Some(estimate(&new, 100)));
}

#[test]
fn the_served_copy_of_a_pack_is_the_one_compared() {
    let grown = in_pack("Grown.bgyml");
    let same = in_pack("Same.bgyml");
    let two = in_pack("Two.bgyml");
    let old_g = zeros(152);
    let old_s = zeros(50);
    let old_t = zeros(100);
    let early_g = zeros(400);
    let early_t = zeros(900);
    let served_g = zeros(600);
    let mut h = FakeSizes::default();
    game(&mut h, &[(&grown, 5352), (&same, 5400), (&two, 5500)]);
    h.game.insert(PACK.to_owned(), archive(&[(&grown, &old_g), (&same, &old_s), (&two, &old_t)]));
    let t = layered(
        &mut h,
        &[
            (PACK, "/mods/01/pack.zs", 0, archive(&[(&grown, &early_g), (&same, &old_s), (&two, &early_t)])),
            (PACK, "/mods/02/pack.zs", 1, archive(&[(&grown, &served_g), (&same, &old_s), (&two, &old_t)])),
        ],
    );
    let out = fitted(&h, &t);
    assert_eq!(out.get(&grown), Some(grow(&grown, 5352, 152, 600)), "the served copy, not the earlier mod's");
    assert_eq!(out.get(&two), Some(5500), "grown only in the copy that is not served");
    assert_eq!(out.get(&same), Some(5400));
}

#[test]
fn a_pack_made_in_the_cache_has_its_members_raised() {
    host_sys::fake::reset();
    let grown = in_pack("Grown.bgyml");
    let old = zeros(152);
    let now = zeros(304);
    let mut h = FakeSizes::default();
    game(&mut h, &[(&grown, 5352)]);
    h.game.insert(PACK.to_owned(), archive(&[(&grown, &old)]));
    h.host.insert(PathBuf::from("/cache/made.pack.zs"), archive(&[(&grown, &now)]));
    let layers = Box::new(Layers::new());
    let mut b = layers.builder();
    b.path(&crate::layers::key(PACK), PACK);
    b.made(&crate::layers::key(PACK), Some(Path::new("/cache/made.pack.zs")));
    let out = fitted(&h, b.table());
    let want = grow(&grown, 5352, 152, 304);
    assert_eq!(out.get(&grown), Some(want), "a pack made from member files is sized too");
    assert!(host_sys::fake::log_lines().iter().any(|(_, l)| {
        l == &format!("mods: resource size table: {grown} in {PACK} (merged): entry 5352 -> {want}")
    }));
}

#[test]
fn an_unreadable_pack_is_named_and_keeps_its_entries() {
    host_sys::fake::reset();
    let grown = in_pack("Grown.bgyml");
    let old = zeros(152);
    let now = zeros(800);
    let mut h = FakeSizes::default();
    game(&mut h, &[(&grown, 5352)]);
    let good = archive(&[(&grown, &old)]);
    h.game.insert(PACK.to_owned(), good.clone());
    // (the mod's copy is not an archive; the game's copy of another pack is not one either; a third decodes to nothing)
    let bad = "Pack/Actor/Made_Up_C.pack.zs";
    let game_bad = "Pack/Actor/Made_Up_B.pack.zs";
    let sealed = "Pack/Actor/Made_Up_D.pack.zs";
    h.game.insert(game_bad.to_owned(), b"not a sarc archive........".to_vec());
    h.game.insert(sealed.to_owned(), archive(&[(&grown, &old)]));
    h.undecoded_game.insert(sealed.to_owned());
    // (the mod's file is there and is not an archive the decoder will return: no content size, or a dictionary)
    h.undecoded_host.insert(PathBuf::from("/m0/bad.zs"));
    let broken = {
        let mut a = good.clone();
        a.truncate(a.len().saturating_sub(40));
        a
    };
    assert!(crate::sarc::members(&broken).is_err(), "the fixture is cut short");
    let t = layered(
        &mut h,
        &[
            (bad, "/m0/bad.zs", 0, b"SARX".to_vec()),
            (game_bad, "/m0/game-bad.zs", 0, archive(&[(&grown, &now)])),
            (sealed, "/m0/sealed.zs", 0, archive(&[(&grown, &now)])),
            ("Pack/Actor/Made_Up_E.pack.zs", "/m0/cut.zs", 0, broken),
        ],
    );
    let fit = fit(&t, &h).unwrap().unwrap();
    assert_eq!((fit.members, fit.packs), (0, 0), "an unreadable pack raises no member");
    // (B and D are the game's files and have no entry, so they stay out. C and E are files the game has not, so they
    // are estimated as files. Their members are not.)
    let out = Restbl::parse(fit.table.as_deref().expect("a pack the game lacks is still a file")).unwrap();
    assert_eq!(out.get(&grown), Some(5352), "members keep the game's entry");
    assert_eq!(out.get("Pack/Actor/Made_Up_B.pack"), None);
    assert!(out.get("Pack/Actor/Made_Up_C.pack").is_some());
    assert_eq!(out.get("Pack/Actor/Made_Up_D.pack"), None);
    assert!(out.get("Pack/Actor/Made_Up_E.pack").is_some());
    let got: Vec<String> =
        host_sys::fake::log_lines().into_iter().map(|(_, l)| l).filter(|l| l.contains("cannot be read")).collect();
    assert_eq!(
        got,
        [
            "mods: Pack/Actor/Made_Up_B.pack.zs: the game's copy cannot be read as a pack: its members keep the game's entries",
            "mods: Pack/Actor/Made_Up_C.pack.zs: the mod's copy cannot be read as a pack: its members keep the game's entries",
            "mods: Pack/Actor/Made_Up_D.pack.zs: the game's copy cannot be read as a pack: its members keep the game's entries",
            "mods: Pack/Actor/Made_Up_E.pack.zs: the mod's copy cannot be read as a pack: its members keep the game's entries",
        ]
    );
}

#[test]
fn a_malformed_archive_keeps_the_games_entries() {
    host_sys::fake::reset();
    let grown = in_pack("Grown.bgyml");
    let body = zeros(16);
    let good = archive(&[(&grown, &body)]);
    assert!(crate::sarc::members(&good).is_ok());
    // (one node: SFAT node count at 0x1A, the node's attributes at 0x24, its range at 0x28, the SFNT header size at 0x34)
    let mut cases: Vec<(&str, Vec<u8>)> = Vec::new();
    let mut count = good.clone();
    count[0x1A..0x1C].copy_from_slice(&200u16.to_le_bytes());
    cases.push(("Pack/Actor/Count.pack.zs", count));
    let mut range = good.clone();
    range[0x28..0x2C].copy_from_slice(&50u32.to_le_bytes());
    range[0x2C..0x30].copy_from_slice(&10u32.to_le_bytes());
    cases.push(("Pack/Actor/Range.pack.zs", range));
    let mut name = good.clone();
    name[0x24..0x28].copy_from_slice(&0x01FF_FFF0u32.to_le_bytes());
    cases.push(("Pack/Actor/Name.pack.zs", name));
    let mut sfnt = good.clone();
    sfnt[0x34..0x36].copy_from_slice(&4u16.to_le_bytes());
    cases.push(("Pack/Actor/Sfnt.pack.zs", sfnt));
    for (_, arc) in &cases {
        assert!(crate::sarc::members(arc).is_err(), "the fixture is not rejected as an archive");
    }
    let mut h = FakeSizes::default();
    game(&mut h, &[(&grown, 5352)]);
    let files: Vec<(&str, &str, usize, Vec<u8>)> = cases
        .iter()
        .enumerate()
        .map(|(i, (rel, arc))| {
            let path = ["/m0/a.zs", "/m0/b.zs", "/m0/c.zs", "/m0/d.zs"][i];
            (*rel, path, 0, arc.clone())
        })
        .collect();
    let t = layered(&mut h, &files);
    let fit = fit(&t, &h).unwrap().unwrap();
    assert_eq!((fit.members, fit.packs), (0, 0), "a malformed archive raises no member");
    let out = Restbl::parse(fit.table.as_deref().expect("a pack the game lacks is still a file")).unwrap();
    assert_eq!(out.get(&grown), Some(5352), "the game's entry for the member stays");
    for (rel, _) in &cases {
        assert!(out.get(key(rel)).is_some(), "{rel} is sized as a file the game has not");
    }
    let lines: Vec<_> =
        host_sys::fake::log_lines().into_iter().map(|(_, l)| l).filter(|l| l.contains("cannot be read")).collect();
    assert_eq!(lines.len(), 4);
    assert!(lines.iter().all(|l| l.contains("the mod's copy cannot be read as a pack")));
}

#[test]
fn a_zs_member_with_no_content_size_counts_as_four_times_its_bytes() {
    let grown = in_pack("Plain.bgyml.zs");
    let key = in_pack("Plain.bgyml");
    // (magic, a header that records no content size, one window byte: six bytes, so four times that)
    let frame = b"\x28\xb5\x2f\xfd\x00\x00".to_vec();
    let (h, t) = pack_host(&[(&key, 5600)], &[(&grown, &frame)], &[(&grown, &frame)]);
    // (the same size both copies: nothing to raise)
    assert_eq!(fit(&t, &h).unwrap().unwrap().table, None);
    // (one byte more in the mod's member: the size is 4 times the bytes, since the frame records none)
    let mut grown_frame = frame.clone();
    grown_frame.push(0);
    let (h, t) = pack_host(&[(&key, 5600)], &[(&grown, &frame)], &[(&grown, &grown_frame)]);
    let out = fitted(&h, &t);
    assert_eq!(out.get(&key), Some(grow(&key, 5600, 24, 28)), "no content size: 4 times the member's bytes");
}

#[test]
fn the_summary_counts_the_members_and_packs() {
    host_sys::fake::reset();
    let grown = in_pack("Grown.bgyml");
    let old = zeros(152);
    let now = zeros(304);
    let mut h = FakeSizes::default();
    game(&mut h, &[(&grown, 5352)]);
    h.game.insert(PACK.to_owned(), archive(&[(&grown, &old)]));
    let layers = Box::new(Layers::new());
    let mut b = layers.builder();
    b.add(&crate::layers::key(PACK), Path::new("/m0/pack.zs"), PACK, 0, 0, false, 0);
    h.host.insert(PathBuf::from("/m0/pack.zs"), archive(&[(&grown, &now)]));
    let fit = b.fit_sizes(&h, Path::new("/g/modcache")).unwrap();
    assert!(fit.table.is_some());
    let lines = host_sys::fake::log_lines();
    assert!(
        lines.iter().any(|(_, l)| {
            l.contains(
                "0 entries raised for mod files (0 added files estimated), 1 for the members of 1 packs, \
                        served from modcache",
            )
        }),
        "the summary counts members and packs: {lines:?}"
    );
}

#[test]
fn the_log_names_at_most_sixteen_members_and_four_packs() {
    host_sys::fake::reset();
    let mut entries = Vec::new();
    let mut orig = Vec::new();
    let mut now = Vec::new();
    let bodies_old: Vec<Vec<u8>> = (0..17).map(|_| zeros(10)).collect();
    let bodies_now: Vec<Vec<u8>> = (0..17).map(|_| zeros(40)).collect();
    let names: Vec<String> = (0..17).map(|i| in_pack(&format!("M{i}.bgyml"))).collect();
    for (i, name) in names.iter().enumerate() {
        entries.push((name.as_str(), 1000));
        orig.push((name.as_str(), bodies_old[i].as_slice()));
        now.push((name.as_str(), bodies_now[i].as_slice()));
    }
    let (h, t) = pack_host(&entries, &orig, &now);
    let out = fitted(&h, &t);
    assert!(names.iter().all(|n| out.get(n).is_some_and(|e| e > 1000)), "all seventeen entries are raised");
    let notes = host_sys::fake::log_lines().into_iter().filter(|(_, l)| l.contains("entry ")).count();
    assert_eq!(notes, 16, "seventeen members raised, sixteen lines");

    host_sys::fake::reset();
    let mut h = FakeSizes::default();
    game(&mut h, &[]);
    let owned: Vec<(String, String, Vec<u8>)> = ["A", "B", "C", "D", "E"]
        .into_iter()
        .map(|n| (format!("Pack/Actor/{n}.pack.zs"), format!("/m0/{n}.zs"), b"nope".to_vec()))
        .collect();
    let refs: Vec<(&str, &str, usize, Vec<u8>)> =
        owned.iter().map(|(rel, path, bytes)| (rel.as_str(), path.as_str(), 0, bytes.clone())).collect();
    let _ = fit(&layered(&mut h, &refs), &h);
    let bad = host_sys::fake::log_lines().into_iter().filter(|(_, l)| l.contains("cannot be read")).count();
    assert_eq!(bad, 4, "a fifth unreadable pack is counted and not named");
}

#[test]
fn nx_update_uses_its_own_size_table_when_the_base_table_remains() {
    host_sys::fake::reset();
    host_sys::fake::put_romfs(&GAME_TABLE.replace(".111.", ".100."), b"base");
    host_sys::fake::put_romfs(GAME_TABLE, b"update");
    host_sys::fake::put_romfs(&GAME_TABLE.replace(".111.", ".999."), b"unrelated");
    assert_eq!(HostSizes.game_table().as_deref(), Some(GAME_TABLE));
}
