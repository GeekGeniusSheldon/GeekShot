//! A small synthetic image and its discovery (no game), for the tests here and in modtool (`mod re`): main from
//! 0x80000000, its code at 0x80001000 and its data at 0x80002000.
//!
//! - `f1` (0x80001000) makes "Hello"'s address, calls `f2`, makes a virtual call through slot 0x30, loads 0x3f800000
//!   into w9, the float 1.0 into s0 and compares x1 with 0x123;
//! - `f2` (0x80001100, exported as `nnMain`) returns;
//! - a vtable at 0x80002100 holds `f1` (slot 0) and `f2` (slot 8);
//! - 0x80002200 holds eight bytes of 0xff (all ones, for a literal load: [`LOAD_ALL_ONES`]).

use cfg::plan::{Function, Plan};
use image::{Image, Module, Segment};
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

/// main's first address.
pub const BASE: u64 = 0x8000_0000;
/// `f1`.
pub const F1: u64 = BASE + 0x1000;
/// `f2`, `nnMain`.
pub const F2: u64 = BASE + 0x1100;
/// "Hello".
pub const HELLO: u64 = BASE + 0x2010;
/// The vtable.
pub const VTABLE: u64 = BASE + 0x2100;
/// Eight bytes of 0xff.
pub const ONES: u64 = BASE + 0x2200;
/// `ldr w3, ONES` and `ldr x4, ONES`, the first at `f1`'s tenth instruction (`F1 + 0x24`): with them before its
/// `ret`, `f1` loads all ones as 4 and as 8 bytes (the facts' `data4` and `data8`).
pub const LOAD_ALL_ONES: [u32; 2] = [0x1800_8ee3, 0x5800_8ec4];
/// main's build id.
pub const BUILD_ID: &str = "0123456789abcdef0123456789abcdef01234567";

/// `f1`'s instructions.
pub const F1_CODE: [u32; 10] = [
    0xb000_0000, // adrp x0, the data's page (one page on)
    0x9100_4000, // add x0, x0, #0x10: "Hello"
    0x9400_003e, // bl f2 (+0xf8)
    0xf940_0028, // ldr x8, [x1]
    0xf940_1908, // ldr x8, [x8, #0x30]
    0xd63f_0100, // blr x8: slot 0x30
    0x52a7_f009, // movz w9, #0x3f80, lsl #16
    0x1e2e_1000, // fmov s0, #1.0
    0xf104_8c3f, // cmp x1, #0x123
    0xd65f_03c0, // ret
];

/// The image and its plan, `f1`'s code as given.
pub fn fixture_with(f1: &[u32]) -> (Image, Plan) {
    let mut mem = vec![0u8; 0x3000];
    for (i, w) in f1.iter().enumerate() {
        mem[0x1000 + 4 * i..0x1004 + 4 * i].copy_from_slice(&w.to_le_bytes());
    }
    mem[0x1100..0x1104].copy_from_slice(&0xd65f_03c0u32.to_le_bytes());
    mem[0x2010..0x2016].copy_from_slice(b"Hello\0");
    mem[0x2100..0x2108].copy_from_slice(&F1.to_le_bytes());
    mem[0x2108..0x2110].copy_from_slice(&F2.to_le_bytes());
    mem[0x2200..0x2208].copy_from_slice(&u64::MAX.to_le_bytes());
    let module = Module {
        name: "main".into(),
        base: BASE,
        size: 0x3000,
        build_id: BUILD_ID.into(),
        segments: vec![
            Segment { name: ".text".into(), addr: BASE, size: 0x2000 },
            Segment { name: ".rodata".into(), addr: BASE + 0x2000, size: 0x1000 },
        ],
    };
    let image = Image::new(BASE, mem, vec![module]).expect("the fixture's image").with_tables(
        Vec::new(),
        BTreeMap::from([("nnMain".to_string(), F2)]),
        Vec::new(),
    );
    let mut plan = Plan { base: BASE, ..Plan::default() };
    let n = f1.len() as u64;
    plan.functions.insert(F1, Function::from_pcs((0..n).map(|i| F1 + 4 * i), BTreeSet::new()));
    plan.functions.insert(F2, Function::from_pcs([F2], BTreeSet::new()));
    plan.entries.extend([F1, F2]);
    (image, plan)
}

/// The image and its plan.
pub fn fixture() -> (Image, Plan) {
    fixture_with(&F1_CODE)
}

/// The fixture's image written into `dir` as a lift writes one (`image.json`, `image.bin`), which `Image::load` reads.
pub fn write_image(dir: &Path) {
    write_image_of(&fixture().0, dir);
}

/// One of the fixture's images (main from [`BASE`], its exports kept) written into `dir` as a lift writes one.
pub fn write_image_of(image: &Image, dir: &Path) {
    std::fs::create_dir_all(dir).expect("the image's folder");
    let bytes = image.read(BASE, 0x3000).expect("the fixture's memory").to_vec();
    let main = image.module("main").expect("main");
    let meta = serde_json::json!({
        "base": BASE, "end": BASE + 0x3000,
        "modules": [{"name": "main", "base": BASE, "size": 0x3000, "build_id": main.build_id, "segments": [
            {"name": ".text", "addr": BASE, "size": 0x2000},
            {"name": ".rodata", "addr": BASE + 0x2000, "size": 0x1000},
        ]}],
        "exports": image.exports(),
    });
    std::fs::write(dir.join("image.bin"), bytes).expect("image.bin");
    std::fs::write(dir.join("image.json"), meta.to_string()).expect("image.json");
}

/// A scratch folder of the test's own under the workspace's target folder (never the system's temp folder, which is
/// RAM on some PCs), emptied.
pub fn scratch(name: &str) -> PathBuf {
    let d = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../../../target/tmp")
        .join(format!("re-index-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).expect("a scratch folder");
    d
}
