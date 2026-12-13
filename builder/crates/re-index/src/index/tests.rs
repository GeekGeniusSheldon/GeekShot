//! Each query over the index of the small synthetic image (no game: crate::testkit).

use super::*;
use crate::testkit::{
    BUILD_ID, F1, F1_CODE, F2, HELLO, LOAD_ALL_ONES, VTABLE, fixture, fixture_with, scratch, write_image_of,
};

/// `image` and `plan` written under `name`'s scratch folder and their index made beside it: the scratch folder, the
/// index's root.
fn indexed_of(name: &str, image: &Image, plan: &Plan) -> (PathBuf, PathBuf) {
    let d = scratch(&format!("index-{name}"));
    let image_dir = d.join("image");
    write_image_of(image, &image_dir);
    let digest = image_digest(&image_dir).unwrap();
    let root = d.join("re");
    std::fs::create_dir_all(&root).unwrap();
    let made = make(image, plan, &image_dir, &digest, &root).unwrap();
    assert!(made.dir.starts_with(&root), "{made:?}");
    (d, root)
}

/// The fixture's index.
fn indexed(name: &str) -> (PathBuf, PathBuf) {
    let (image, plan) = fixture();
    indexed_of(name, &image, &plan)
}

/// The index folders under `root`.
fn indexes(root: &Path) -> Vec<String> {
    let mut v: Vec<String> = std::fs::read_dir(root)
        .unwrap()
        .flatten()
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n != CURRENT && !n.starts_with('.'))
        .collect();
    v.sort();
    v
}

fn rows(a: &Answer) -> &[Row] {
    match a {
        Answer::Rows(r) => r,
        other => panic!("not rows: {other:?}"),
    }
}

fn get<'a>(row: &'a Row, key: &str) -> &'a Value {
    &row.iter().find(|(k, _)| *k == key).unwrap_or_else(|| panic!("no {key} in {row:?}")).1
}

#[test]
fn an_index_is_made_whole_and_named_current() {
    let (d, root) = indexed("made");
    let first = std::fs::read_to_string(root.join(CURRENT)).unwrap();
    assert!(first.starts_with(&format!("{}-", &BUILD_ID[..16])) && index_name(&first), "{first}");
    let ix = Index::current(&root).unwrap();
    let meta = ix.meta();
    assert_eq!(meta["re_index"], FORMAT);
    assert_eq!(meta["build"], BUILD_ID);
    assert_eq!(meta["notice"], NOTICE);
    assert_eq!(meta["image_sha256"], image_digest(&d.join("image")).unwrap());
    assert_eq!(meta["counts"]["functions"], 2);
    assert_eq!(indexes(&root), std::slice::from_ref(&first), "the index and current, nothing else left");
    // (made again: a new folder named current; the one a query holds open kept, however many come after; once let
    // go, the next index removes it)
    let (image, plan) = fixture();
    let digest = image_digest(&d.join("image")).unwrap();
    let names = |m: &Made| m.dir.file_name().unwrap().to_string_lossy().into_owned();
    let second = make(&image, &plan, &d.join("image"), &digest, &root).unwrap();
    let mut want = vec![first.clone(), names(&second)];
    want.sort();
    assert_eq!(indexes(&root), want);
    let third = make(&image, &plan, &d.join("image"), &digest, &root).unwrap();
    let mut want = vec![first.clone(), names(&third)];
    want.sort();
    assert_eq!(indexes(&root), want, "the held one kept, the second (held by nobody) gone");
    assert!(ix.calls(F2, true, 1).is_ok() && ix.constants("0x123").is_ok(), "the index opened first still reads");
    drop(ix);
    let fourth = make(&image, &plan, &d.join("image"), &digest, &root).unwrap();
    assert_eq!(indexes(&root), [names(&fourth)], "let go: removed");
    let third = fourth;
    assert_eq!(Index::current(&root).unwrap().dir(), third.dir);
    assert!(Index::current(&d).unwrap_err().contains("no index yet"));
    // (an index marked gone, as make marks one while it holds it, is not opened)
    std::fs::write(third.dir.join(GONE), b"").unwrap();
    assert!(Index::open(&third.dir).unwrap_err().contains("no index there"));
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn indexes_made_at_once_leave_current_naming_one_that_is_there() {
    let (d, root) = indexed("at-once");
    let image_dir = d.join("image");
    let digest = image_digest(&image_dir).unwrap();
    for _ in 0..5 {
        std::thread::scope(|s| {
            for _ in 0..4 {
                s.spawn(|| {
                    let (image, plan) = fixture();
                    make(&image, &plan, &image_dir, &digest, &root).unwrap();
                });
            }
        });
        let ix = Index::current(&root).unwrap();
        assert!(ix.dir().join("functions.tsv").is_file(), "current names an index that is there");
        assert!(indexes(&root).iter().filter(|n| !n.starts_with('.')).count() <= 2, "{:?}", indexes(&root));
    }
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn queries_racing_removals_always_read_a_whole_index() {
    // (one thread makes index after index, each removing the older ones; others open the current one and query it
    // meanwhile: every query reads a whole index, never one being removed)
    let (d, root) = indexed("race");
    let image_dir = d.join("image");
    let digest = image_digest(&image_dir).unwrap();
    let done = std::sync::atomic::AtomicBool::new(false);
    std::thread::scope(|s| {
        // (the writer says it is done whether it made all its indexes or failed, so the queries stop either way, and
        // its result is checked once they have)
        let writer = s.spawn(|| {
            let (image, plan) = fixture();
            let made = (0..40).try_for_each(|_| make(&image, &plan, &image_dir, &digest, &root).map(drop));
            done.store(true, std::sync::atomic::Ordering::Relaxed);
            made
        });
        for _ in 0..3 {
            s.spawn(|| {
                let mut queries = 0;
                while !done.load(std::sync::atomic::Ordering::Relaxed) || queries == 0 {
                    let ix = Index::current(&root).unwrap();
                    assert_eq!(rows(&ix.calls(F2, true, 1).unwrap()).len(), 1);
                    assert_eq!(rows(&ix.constants("0x123").unwrap()).len(), 1);
                    assert_eq!(ix.strings("Hello", false).unwrap().json()[0]["text"], "Hello");
                    assert!(matches!(ix.disassembly(F1).unwrap(), Answer::Lines(l) if l.len() == 10));
                    queries += 1;
                }
            });
        }
        writer.join().unwrap().unwrap();
    });
    // (one a query held during the last make is kept by it; the next make, with nothing held, removes it)
    assert!(indexes(&root).len() <= 4, "at most the current one and those held: {:?}", indexes(&root));
    let (image, plan) = fixture();
    make(&image, &plan, &image_dir, &digest, &root).unwrap();
    assert_eq!(indexes(&root).len(), 1, "every older one removed once let go");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn a_read_only_lock_file_still_lets_queries_read() {
    let (d, root) = indexed("lock-read-only");
    let lock = root.join(".lock");
    let mut perms = std::fs::metadata(&lock).unwrap().permissions();
    perms.set_readonly(true);
    std::fs::set_permissions(&lock, perms.clone()).unwrap();
    let ix = Index::current(&root).unwrap();
    assert_eq!(rows(&ix.calls(F2, true, 1).unwrap()).len(), 1);
    drop(ix);
    #[allow(clippy::permissions_set_readonly_false)]
    perms.set_readonly(false);
    std::fs::set_permissions(&lock, perms).unwrap();
    // (no lock file at all: one is made, so a make starting meanwhile waits for the query)
    std::fs::remove_file(&lock).unwrap();
    assert!(Index::current(&root).is_ok());
    assert!(lock.is_file(), "the query made the lock file");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn a_lock_that_fails_leaves_no_staged_index() {
    let (d, root) = indexed("lock-fails");
    let before = indexes(&root);
    std::fs::remove_file(root.join(".lock")).unwrap();
    std::fs::create_dir(root.join(".lock")).unwrap();
    let (image, plan) = fixture();
    let digest = image_digest(&d.join("image")).unwrap();
    assert!(make(&image, &plan, &d.join("image"), &digest, &root).is_err());
    let all: Vec<String> =
        std::fs::read_dir(&root).unwrap().flatten().map(|e| e.file_name().to_string_lossy().into_owned()).collect();
    assert!(!all.iter().any(|n| n.starts_with(".part-")), "{all:?}");
    assert_eq!(indexes(&root), before, "the index there before is current still");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn an_images_build_id_never_names_a_folder_outside_the_root() {
    let (image, plan) = fixture();
    let mut module = image.module("main").unwrap().clone();
    module.build_id = "../../outside".into();
    let mem = image.read(crate::testkit::BASE, 0x3000).unwrap().to_vec();
    let bad = Image::new(crate::testkit::BASE, mem, vec![module]).unwrap();
    let (d, root) = indexed_of("bad-build", &bad, &plan);
    let names = indexes(&root);
    assert!(names.len() == 1 && names[0].starts_with("unknown-"), "{names:?}");
    assert_eq!(Index::current(&root).unwrap().meta()["build"], "../../outside", "said, never a path");
    for current in ["../re", "/etc", ".part-x", "0123-", "x-1", ""] {
        std::fs::write(root.join(CURRENT), current).unwrap();
        assert!(Index::current(&root).unwrap_err().contains("not an index's name"), "{current:?}");
    }
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn a_function_is_named_by_export_or_address() {
    let (d, root) = indexed("names");
    let ix = Index::current(&root).unwrap();
    assert_eq!(ix.function("nnMain").unwrap(), F2);
    assert_eq!(ix.function("f_80001000").unwrap(), F1);
    assert_eq!(ix.function("0x80001000").unwrap(), F1);
    assert_eq!(ix.function("80001000").unwrap(), F1);
    assert_eq!(ix.function("80001004").unwrap_err(), "80001004: not an entry; it is inside f_80001000");
    assert_eq!(ix.function("80000000").unwrap_err(), "80000000: no function of the lift starts there");
    assert_eq!(ix.function("nothing").unwrap_err(), "nothing: no function or export of that name");
    assert_eq!(ix.function("f_zz").unwrap_err(), "f_zz: no function or export of that name");
    assert_eq!(ix.name(F2).unwrap(), "nnMain");
    assert_eq!(ix.name(F1).unwrap(), "f_80001000");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn an_export_that_looks_like_an_address_is_found_by_name() {
    let (image, plan) = fixture();
    let exports = std::collections::BTreeMap::from([("nnMain".to_string(), F2), ("f_main".to_string(), F1)]);
    let image = image.with_tables(Vec::new(), exports, Vec::new());
    let (d, root) = indexed_of("f-export", &image, &plan);
    let ix = Index::current(&root).unwrap();
    assert_eq!(ix.function("f_main").unwrap(), F1);
    assert_eq!(ix.function("f_80001100").unwrap(), F2, "an address's form stays an address");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn fn_says_what_the_function_does() {
    let (d, root) = indexed("fn");
    let ix = Index::current(&root).unwrap();
    let a = ix.function_info(F1).unwrap();
    let j = a.json();
    assert_eq!(j["function"], "f_80001000");
    assert_eq!(j["instructions"], 10);
    assert_eq!(j["module"], "main");
    assert_eq!(j["runs"], "80001000-80001028");
    assert_eq!(j["callers"], 0);
    assert_eq!(
        j["calls"],
        json!([{"kind": "bl", "target": "nnMain", "slot": null}, {"kind": "vcall", "target": null, "slot": "30"}])
    );
    assert_eq!(j["strings"], json!([{"addr": format!("{HELLO:x}"), "text": "Hello"}]));
    assert_eq!(j["in_tables"], json!([{"table": format!("{VTABLE:x}"), "slot": "0"}]));
    let text = a.text();
    assert!(text.contains(&"function: f_80001000".to_string()), "{text:?}");
    assert!(text.contains(&"  kind=bl target=nnMain".to_string()), "{text:?}");
    assert!(text.contains(&"  kind=vcall slot=30".to_string()), "{text:?}");
    assert_eq!(ix.function_info(F2).unwrap().json()["callers"], 1);
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn callers_and_callees() {
    let (d, root) = indexed("calls");
    let ix = Index::current(&root).unwrap();
    let up = ix.calls(F2, true, 1).unwrap();
    assert_eq!(
        up.json(),
        json!([{"depth": 1, "function": "f_80001000", "from": "nnMain", "pc": "80001008", "kind": "bl"}])
    );
    assert_eq!(up.text(), ["depth=1  function=f_80001000  from=nnMain  pc=80001008  kind=bl"]);
    let down = ix.calls(F1, false, 3).unwrap();
    let r = rows(&down);
    assert_eq!(r.len(), 2, "{r:?}");
    assert_eq!(get(&r[0], "function"), "nnMain");
    assert_eq!(get(&r[1], "kind"), "vcall slot 30");
    assert!(get(&r[1], "function").is_null());
    assert_eq!(ix.calls(F1, true, 2).unwrap().text(), ["(none)"]);
    assert!(rows(&ix.calls(F1, false, 0).unwrap()).is_empty(), "depth 0: nothing");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn xrefs_of_a_string_and_of_a_function() {
    let (d, root) = indexed("xrefs");
    let ix = Index::current(&root).unwrap();
    assert_eq!(ix.xrefs(HELLO).unwrap().json(), json!([{"kind": "addr", "function": "f_80001000", "pc": "80001004"}]));
    assert_eq!(
        ix.xrefs(F2).unwrap().json(),
        json!([
            {"kind": "bl", "function": "f_80001000", "pc": "80001008"},
            {"kind": "pointer", "addr": "80002108", "table": format!("{VTABLE:x}"), "slot": "8"},
        ])
    );
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn strings_by_text_and_by_regex() {
    let (d, root) = indexed("strings");
    let ix = Index::current(&root).unwrap();
    let want = json!([{"addr": format!("{HELLO:x}"), "text": "Hello", "functions": ["f_80001000"]}]);
    assert_eq!(ix.strings("ell", false).unwrap().json(), want);
    assert_eq!(ix.strings("^H.l+o$", true).unwrap().json(), want);
    assert_eq!(ix.strings("^H.l+o$", false).unwrap().json(), json!([]), "not a regex without --regex");
    assert!(ix.strings("(", true).is_err());
    assert_eq!(ix.strings("ell", false).unwrap().text(), ["addr=80002010  text=\"Hello\"  functions=[f_80001000]"]);
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn constants_of_each_kind() {
    let (d, root) = indexed("consts");
    let ix = Index::current(&root).unwrap();
    assert_eq!(
        ix.constants("0x123").unwrap().json(),
        json!([{"function": "f_80001000", "pc": "80001020", "kind": "imm", "bits": "123", "as": "291"}])
    );
    assert_eq!(ix.constants("291").unwrap().json(), ix.constants("0x123").unwrap().json());
    let one = ix.constants("1065353216").unwrap();
    let kinds: Vec<&Value> = rows(&one).iter().map(|r| get(r, "kind")).collect();
    assert_eq!(kinds, [&json!("mov"), &json!("fimm")]);
    assert!(rows(&ix.constants("-1").unwrap()).is_empty());
    assert!(ix.constants("x").is_err());
    let _ = std::fs::remove_dir_all(&d);
    // (all ones loaded as 4 and as 8 bytes: -1 finds both, its 32 bits and its 64)
    let mut code = F1_CODE[..9].to_vec();
    code.extend(LOAD_ALL_ONES);
    code.push(F1_CODE[9]);
    let (image, plan) = fixture_with(&code);
    let (d, root) = indexed_of("consts-loaded", &image, &plan);
    let ix = Index::current(&root).unwrap();
    assert_eq!(
        ix.constants("-1").unwrap().json(),
        json!([
            {"function": "f_80001000", "pc": "80001024", "kind": "data4", "bits": "ffffffff", "as": "-1"},
            {"function": "f_80001000", "pc": "80001028", "kind": "data8", "bits": "ffffffffffffffff", "as": "-1"},
        ])
    );
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn a_damaged_constant_is_named_not_skipped() {
    let (d, root) = indexed("consts-damaged");
    let ix = Index::current(&root).unwrap();
    let consts = ix.dir().join("consts.tsv");
    let text = std::fs::read_to_string(&consts).unwrap();
    std::fs::write(&consts, format!("{text}80001000\t80001000\timm\tnot-hex\n")).unwrap();
    assert_eq!(ix.constants("0x123").unwrap_err(), "consts.tsv, line 4: not the facts' format: index again");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn a_vtable_and_a_functions_slots() {
    let (d, root) = indexed("vtable");
    let ix = Index::current(&root).unwrap();
    assert_eq!(
        ix.vtable(VTABLE).unwrap().json(),
        json!([
            {"slot": "0", "addr": "80002100", "function": "f_80001000"},
            {"slot": "8", "addr": "80002108", "function": "nnMain"},
        ])
    );
    assert_eq!(rows(&ix.vtable(VTABLE + 8).unwrap()).len(), 1, "from the address on");
    assert_eq!(ix.vtable(VTABLE - 8).unwrap_err(), "800020f8: no function pointer there");
    assert_eq!(ix.vslot(F2).unwrap().json(), json!([{"table": "80002100", "slot": "8", "vcalls_of_slot": 0}]));
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn dis_names_targets_and_strings_and_checks_the_image() {
    let (d, root) = indexed("dis");
    let ix = Index::current(&root).unwrap();
    let Answer::Lines(lines) = ix.disassembly(F1).unwrap() else { panic!("lines") };
    assert_eq!(lines.len(), 10, "{lines:?}");
    assert!(
        lines[1].starts_with("80001004  91004000  add ") && lines[1].ends_with("  ; 80002010 \"Hello\""),
        "{lines:?}"
    );
    assert!(lines[2].ends_with("-> 80001100 <nnMain>"), "{lines:?}");
    // (another image where the index's was: refused)
    let bin = d.join("image/image.bin");
    let mut bytes = std::fs::read(&bin).unwrap();
    bytes[0x1100] ^= 1;
    std::fs::write(&bin, bytes).unwrap();
    assert!(ix.disassembly(F1).unwrap_err().contains("not the image the index was made of"));
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn a_facts_folder_without_index_json_is_read_but_has_no_image() {
    let d = scratch("index-bare");
    let (image, plan) = fixture();
    facts::write(&image, &plan, &d).unwrap();
    let ix = Index::open(&d).unwrap();
    assert!(ix.meta().is_null());
    assert_eq!(ix.function("nnMain").unwrap(), F2);
    assert!(ix.disassembly(F1).unwrap_err().contains("names no image"));
    assert!(Index::open(&d.join("nothing")).unwrap_err().contains("no index there"));
    std::fs::write(d.join(META), json!({"re_index": FORMAT, "image": d.display().to_string()}).to_string()).unwrap();
    let no_digest = Index::open(&d).unwrap().disassembly(F1).unwrap_err();
    assert!(no_digest.contains("no image's digest"), "an image never checked is not read: {no_digest}");
    std::fs::write(d.join(META), r#"{"re_index": 99}"#).unwrap();
    assert!(Index::open(&d).unwrap_err().contains("another format"));
    std::fs::write(d.join(META), "{}").unwrap();
    assert!(Index::open(&d).unwrap_err().contains("another format"), "no format: another's");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn a_damaged_file_is_named() {
    let d = scratch("index-damaged");
    let (image, plan) = fixture();
    facts::write(&image, &plan, &d).unwrap();
    std::fs::write(d.join("calls.tsv"), "80001000\t80001008\tbl\t80001100\t0\nnot a line\n").unwrap();
    let ix = Index::open(&d).unwrap();
    assert_eq!(ix.calls(F2, true, 1).unwrap_err(), "calls.tsv, line 2: not the facts' format: index again");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn addresses_and_numbers() {
    assert_eq!(address("0x80001000").unwrap(), F1);
    assert_eq!(address("f_80001000").unwrap(), F1);
    assert_eq!(address("80001000").unwrap(), F1);
    assert!(address("zz").is_err());
    assert_eq!(number("291").unwrap(), 291);
    assert_eq!(number("0x123").unwrap(), 291);
    assert_eq!(number("-0x10").unwrap(), -16);
    assert_eq!(number("0xffffffffffffffff").unwrap(), i128::from(u64::MAX));
    for bad in [
        "12a",
        "--5",
        "-+5",
        "+5",
        "-",
        "0x",
        "0x-1",
        "18446744073709551616",
        "-170141183460469231731687303715884105728",
    ] {
        assert!(number(bad).is_err(), "{bad}");
    }
}
