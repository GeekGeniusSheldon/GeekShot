//! The `gamebanana*` ops on the fake network: off until turned on, a file of each kind installed (a ZIP of a Longshot
//! mod's folder, a RAR of `.lsmod`s, a 7z of a mod in the emulators' layout) with its origin, a plan, a replace, the
//! updates, and a pack's pinned files checked by their content hash.

use std::rc::Rc;

use serde_json::{Value, json};

use super::super::{Env, perform};
use crate::gamebanana::tests::{profile_page, serve_page};
use crate::net::FakeNet;
use crate::ops::{
    Caller, GamebananaInstall, GamebananaMod, GamebananaSearch, GamebananaSwitch, GamebananaUpdates, InstalledArgs, Op,
    OpError, PathArgs, Replace,
};
use crate::profile::Profile;
use crate::testing::{FakeBuilder, Scratch};
use crate::unpack::tests::{RarEntry, rar4, sevenz};

struct World {
    b: FakeBuilder,
    net: Rc<FakeNet>,
    _profiles: Scratch,
}

impl World {
    fn new(name: &str) -> Self {
        let mut b = FakeBuilder::new(name);
        let profiles = Scratch::new(&format!("{name}-profiles"));
        let dir = profiles.path().join("profiles").join("one");
        std::fs::create_dir_all(&dir).unwrap();
        b.profile_dir = Some(dir);
        let w = Self { b, net: Rc::new(FakeNet::default()), _profiles: profiles };
        w.cli(Op::Gamebanana(GamebananaSwitch { on: Some(true) }));
        w
    }

    fn op(&self, caller: Caller, op: Op) -> Result<Value, OpError> {
        let net: Rc<dyn crate::net::Net> = self.net.clone();
        self.b.with(|cx| {
            let env = Env { cx, net, id: 7, events: &|_| {}, cancelled: &|| false };
            perform(caller, op, &env)
        })
    }

    fn cli(&self, op: Op) -> Value {
        self.op(Caller::Cli, op).unwrap_or_else(|e| panic!("{}: {}", e.code, e.text))
    }

    fn profile(&self) -> Profile {
        Profile::read(self.b.profile_dir.as_ref().unwrap()).unwrap()
    }

    /// The GameBanana mod `id` offering `files` (each `(id, name, bytes)`), all current.
    fn offer(&self, id: u64, name: &str, files: &[(u64, &str, Vec<u8>)]) {
        let listed: Vec<(u64, &str, bool)> = files.iter().map(|(f, n, _)| (*f, *n, false)).collect();
        let mut page = profile_page(id, name, &listed);
        // (each file's size as GameBanana lists it: a plan's download is kept by it)
        for (k, (_, _, bytes)) in files.iter().enumerate() {
            page["_aFiles"][k]["_nFilesize"] = json!(bytes.len());
        }
        serve_page(&self.net, &page);
        for (f, _, bytes) in files {
            self.net.serve(&format!("https://gamebanana.com/dl/{f}"), bytes.clone());
        }
    }

    fn install(&self, m: u64, file: u64, id: Option<&str>, plan: bool, replace: &[&str]) -> Result<Value, OpError> {
        let replace = Replace::Only(replace.iter().map(|r| (*r).to_owned()).collect());
        let (id, sha256) = (id.map(str::to_owned), std::collections::BTreeMap::new());
        self.op(Caller::Cli, Op::GamebananaInstall(GamebananaInstall { mod_id: m, file, id, plan, replace, sha256 }))
    }
}

fn manifest(id: &str, version: &str) -> Vec<u8> {
    format!("id = \"{id}\"\nname = \"{id}\"\nversion = \"{version}\"\n").into_bytes()
}

fn zip(files: &[(&str, &[u8])]) -> Vec<u8> {
    crate::zip::make(files.iter().copied()).expect("a zip")
}

#[test]
fn gamebanana_is_off_until_turned_on_and_never_the_games() {
    let w = World::new("gb-off");
    w.cli(Op::Gamebanana(GamebananaSwitch { on: Some(false) }));
    assert_eq!(w.cli(Op::Gamebanana(GamebananaSwitch::default())), json!({"on": false}));
    // (every op that asks GameBanana says it is off by its own code, not `refused`: the switch alone still answers)
    for op in [
        Op::GamebananaSearch(GamebananaSearch::default()),
        Op::GamebananaDetails(GamebananaMod { mod_id: 1 }),
        Op::GamebananaUpdates(GamebananaUpdates {}),
        Op::GamebananaInstall(GamebananaInstall {
            mod_id: 1,
            file: 2,
            id: None,
            plan: true,
            replace: Replace::Unset,
            sha256: Default::default(),
        }),
        Op::GamebananaAdopt(crate::ops::GamebananaAdopt { id: "me/x".into(), mod_id: 1, file: 2 }),
    ] {
        assert_eq!(w.op(Caller::Cli, op).map_err(|e| e.code), Err("gamebanana_off".into()));
    }
    assert!(w.net.log.lock().unwrap().is_empty(), "nothing asked of GameBanana while it is off");
    assert_eq!(
        w.op(Caller::Game, Op::Gamebanana(GamebananaSwitch { on: Some(true) })).map_err(|e| e.code),
        Err("refused".into())
    );
    assert_eq!(
        w.op(Caller::Game, Op::GamebananaUpdates(GamebananaUpdates {})).map_err(|e| e.code),
        Err("refused".into())
    );
}

#[test]
fn a_zip_of_a_mods_folder_is_installed_with_its_origin() {
    let w = World::new("gb-zip");
    let m = manifest("mooki/hud", "1.2.0");
    w.offer(5, "Hud", &[(7, "hud.zip", zip(&[("Hud/mod.toml", &m), ("Hud/README.md", b"# hud\n")]))]);
    let plan = w.install(5, 7, None, true, &[]).expect("a plan");
    assert_eq!(plan["mods"][0]["id"], "mooki/hud", "{plan}");
    assert_eq!(plan["mods"][0]["kind"], "folder");
    assert!(w.profile().entry("mooki/hud").is_none(), "a plan installs nothing");
    let r = w.install(5, 7, None, false, &[]).expect("installed");
    assert_eq!(r["mods"][0]["id"], "mooki/hud", "{r}");
    let e = w.profile().entry("mooki/hud").cloned().expect("in the profile");
    let origin = crate::gamebanana::Origin::of_entry(&e).expect("its origin");
    assert_eq!((origin.mod_id, origin.file, origin.file_name.as_str(), origin.name.as_str()), (5, 7, "hud.zip", "Hud"));
    let inst = w.cli(Op::Installed(InstalledArgs::default()));
    let row = inst["mods"].as_array().unwrap().iter().find(|m| m["id"] == "mooki/hud").expect("listed").clone();
    assert_eq!(row["gamebanana"]["mod"], 5, "{row}");
    let details = w.cli(Op::GamebananaDetails(GamebananaMod { mod_id: 5 }));
    assert_eq!(details["installed"], json!([{"id": "mooki/hud", "file": 7}]));
    // (again: refused without replace)
    assert_eq!(w.install(5, 7, None, false, &[]).map_err(|e| e.code), Err("refused".into()));
    w.install(5, 7, None, false, &["mooki/hud"]).expect("replaced");
    // (the same mod added from the player's own disk is no longer GameBanana's)
    let own = Scratch::new("gb-zip-own");
    own.write("Hud/mod.toml", manifest("mooki/hud", "1.3.0"));
    let path = own.path().join("Hud").to_string_lossy().into_owned();
    w.cli(Op::AddFile(PathArgs { path, plan: false, replace: Replace::Only(vec!["mooki/hud".into()]), name: None }));
    let e = w.profile().entry("mooki/hud").cloned().unwrap();
    assert!(crate::gamebanana::Origin::of_entry(&e).is_none());
}

#[test]
fn a_rar_of_packages_installs_each_or_the_one_asked_for() {
    let w = World::new("gb-rar");
    let a = zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]);
    let b = zip(&[("mod.toml", &manifest("mooki/b", "1.0.0"))]);
    let rar = rar4(&[RarEntry::file("pack/a.lsmod", &a), RarEntry::file("pack/b.LSMOD", &b)]);
    w.offer(6, "Two", &[(8, "two.rar", rar)]);
    let one = w.install(6, 8, Some("mooki/b"), false, &[]).expect("one");
    assert_eq!(one["mods"].as_array().unwrap().len(), 1);
    assert!(w.profile().entry("mooki/a").is_none() && w.profile().entry("mooki/b").is_some());
    let none = w.install(6, 8, Some("mooki/c"), false, &[]);
    assert_eq!(none.map_err(|e| e.code), Err("not_found".into()));
    let both = w.install(6, 8, None, false, &["mooki/b"]).expect("both");
    assert_eq!(both["mods"].as_array().unwrap().len(), 2, "{both}");
    assert!(w.profile().entry("mooki/a").is_some());
}

#[test]
fn a_7z_of_an_emulator_mod_is_named_after_its_gamebanana_mod() {
    let w = World::new("gb-7z");
    let archive = sevenz(&[("romfs/UI/a.bin", b"data"), ("romfs/UI/.hidden", b"x"), ("cheats/c.txt", b"c")], |_| {});
    w.offer(9, "Better Sprint", &[(11, "sprint.7z", archive)]);
    let before = w.net.downloads.lock().unwrap().len();
    let plan = w.install(9, 11, None, true, &[]).expect("a plan");
    assert!(w.profile().entry("local/better-sprint").is_none(), "a plan installs nothing");
    let kept = w.b.cache.path().join("mods/gamebanana-downloads");
    assert_eq!(std::fs::read_dir(&kept).unwrap().count(), 1, "the plan's download kept");
    let r = w.install(9, 11, None, false, &[]).expect("imported");
    assert_eq!(w.net.downloads.lock().unwrap().len(), before + 1, "the install takes the plan's download");
    assert_eq!(std::fs::read_dir(&kept).unwrap().count(), 0, "and removes it");
    assert_eq!(r["mods"][0]["id"], "local/better-sprint", "{r}");
    assert_eq!(r["mods"][0]["kind"], "import");
    // (the plan says the content hash the import gives: a pack pins the mod without installing it)
    assert_eq!(plan["mods"][0]["sha256"], r["mods"][0]["sha256"], "{plan} {r}");
    assert!(r["mods"][0]["sha256"].as_str().is_some_and(|h| h.len() == 64), "{r}");
    let e = w.profile().entry("local/better-sprint").cloned().expect("in the profile");
    assert_eq!(crate::gamebanana::Origin::of_entry(&e).unwrap().named.as_deref(), Some("Better Sprint"));
}

#[test]
fn a_file_of_no_mod_an_archived_one_or_another_kind_is_refused() {
    let w = World::new("gb-refused");
    w.offer(12, "Bad", &[(13, "notes.zip", zip(&[("readme.txt", b"hi")])), (14, "tool.exe", b"MZ".to_vec())]);
    assert_eq!(w.install(12, 13, None, false, &[]).map_err(|e| e.code), Err("not_found".into()));
    assert_eq!(w.install(12, 14, None, false, &[]).map_err(|e| e.code), Err("refused".into()));
    assert_eq!(w.install(12, 99, None, false, &[]).map_err(|e| e.code), Err("not_found".into()));
    let mut page = profile_page(15, "Old", &[(16, "old.zip", true)]);
    page["_aFiles"][0]["_bIsArchived"] = true.into();
    serve_page(&w.net, &page);
    assert_eq!(w.install(15, 16, None, false, &[]).map_err(|e| e.code), Err("not_found".into()));
}

#[test]
fn updates_are_a_newer_upload_of_the_same_file_or_the_one_file_that_replaced_it() {
    let w = World::new("gb-updates");
    let m = manifest("mooki/hud", "1.0.0");
    // (GameBanana's own names: a mod's files are often variants, each with a random suffix of five hex digits)
    w.offer(746156, "Guarding", &[(1927637, "hero_manual_guarding_lb_35db6.zip", zip(&[("mod.toml", &m)]))]);
    w.install(746156, 1927637, None, false, &[]).expect("installed");
    assert_eq!(w.cli(Op::GamebananaUpdates(GamebananaUpdates {})), json!([]));
    let variants = [
        (1927644, "hero_sword_deflecting_f894e.zip", false),
        (1927643, "hero_sword_deflecting_rb_69442.zip", false),
        (1927642, "hero_sword_deflecting_lb_4c356.zip", false),
        (1927638, "hero_manual_guarding_76439.zip", false),
        (1927639, "hero_manual_guarding_rb_9e969.zip", false),
        (1927637, "hero_manual_guarding_lb_35db6.zip", false),
    ];
    serve_page(&w.net, &profile_page(746156, "Guarding", &variants));
    assert_eq!(w.cli(Op::GamebananaUpdates(GamebananaUpdates {})), json!([]), "variants are not updates");
    // (the same file uploaded again: its suffix new, its id higher; an older upload of it is not newer)
    let mut again = variants.to_vec();
    again.push((1927700, "hero_manual_guarding_lb_0a1f2.zip", false));
    again.push((1927600, "hero_manual_guarding_lb_99999.zip", false));
    again.push((1927701, "HERO_Manual_Guarding_LB.zip", false));
    serve_page(&w.net, &profile_page(746156, "Guarding", &again));
    let u = w.cli(Op::GamebananaUpdates(GamebananaUpdates {}));
    assert_eq!(u[0]["id"], "mooki/hud", "{u}");
    let files: Vec<&Value> = u[0]["files"].as_array().unwrap().iter().map(|f| &f["file"]).collect();
    assert_eq!(files, [&json!(1927701), &json!(1927700)], "{u}");
    assert_eq!(u[0]["gone"], false);
    // (the installed file gone and one file left: that one replaced it, whatever its name)
    serve_page(
        &w.net,
        &profile_page(
            746156,
            "Guarding",
            &[(1927637, "hero_manual_guarding_lb_35db6.zip", true), (1927800, "guarding_v2_abcde.zip", false)],
        ),
    );
    let u = w.cli(Op::GamebananaUpdates(GamebananaUpdates {}));
    assert_eq!(u[0]["gone"], true, "{u}");
    assert_eq!(u[0]["files"][0]["file"], 1927800, "{u}");
    // (gone, and several files left: none of them is called its update)
    serve_page(&w.net, &profile_page(746156, "Guarding", &variants[..5]));
    let u = w.cli(Op::GamebananaUpdates(GamebananaUpdates {}));
    assert_eq!((&u[0]["gone"], &u[0]["files"]), (&json!(true), &json!([])), "{u}");
}

#[test]
fn a_pins_files_are_kept_only_with_their_content_hash() {
    let w = World::new("gb-pin");
    let files = [("mod.toml".to_owned(), manifest("mooki/hud", "1.0.0"))];
    let hash = crate::hash::of_files(files.iter().map(|(p, b)| (p.as_str(), b.as_slice())));
    w.offer(5, "Hud", &[(7, "hud.zip", zip(&[("Hud/mod.toml", &files[0].1)]))]);
    w.offer(6, "Other", &[(8, "other.zip", zip(&[("mod.toml", &manifest("o/x", "1.0.0"))]))]);
    let pinned = |id: &str, sha: &str, at: (u64, u64)| {
        w.b.with(|cx| {
            let net: Rc<dyn crate::net::Net> = w.net.clone();
            let env = Env { cx, net, id: 1, events: &|_| {}, cancelled: &|| false };
            super::pinned_files(&env, id, sha, (at.0, at.1, None))
        })
    };
    let ok = pinned("mooki/hud", &hash, (5, 7)).unwrap_or_else(|e| panic!("{}: {}", e.code, e.text));
    assert!(ok.dir.join("mod.toml").is_file());
    let code = |r: Result<super::Pinned, OpError>| r.map(|_| ()).map_err(|e| e.code);
    assert_eq!(code(pinned("mooki/hud", &"0".repeat(64), (5, 7))), Err("hash_mismatch".into()));
    assert_eq!(code(pinned("mooki/other", &hash, (5, 7))), Err("not_found".into()));
    // (the file is bound to its mod: another mod's page that lists no such file is not it)
    assert_eq!(code(pinned("mooki/hud", &hash, (6, 7))), Err("not_found".into()));
    // (asked again: downloaded again, a pin's download never kept, and each op's folder its own: one gone leaves the
    // other)
    let before = w.net.downloads.lock().unwrap().len();
    let again = pinned("mooki/hud", &hash, (5, 7)).expect("again");
    assert_eq!(w.net.downloads.lock().unwrap().len(), before + 1);
    assert_ne!(again.dir, ok.dir);
    drop(ok);
    assert!(again.dir.join("mod.toml").is_file());
    // (GameBanana off: refused, the kept download never read)
    w.cli(Op::Gamebanana(GamebananaSwitch { on: Some(false) }));
    assert_eq!(code(pinned("mooki/hud", &hash, (5, 7))), Err("gamebanana_off".into()));
}

#[test]
fn adopt_records_an_origin_only_for_a_file_that_holds_the_mod_as_it_is() {
    let w = World::new("gb-adopt");
    let dir = w.b.profile_dir.clone().unwrap();
    let src = crate::testing::Scratch::new("gb-adopt-src");
    // (a Longshot mod added from disk, and an emulator mod imported from a 7z under the name its file had)
    let m = manifest("mooki/hud", "1.0.0");
    let hud = zip(&[("Hud/mod.toml", &m)]);
    std::fs::write(src.path().join("hud.zip"), &hud).unwrap();
    w.cli(Op::AddFile(PathArgs {
        path: src.path().join("hud.zip").to_string_lossy().into_owned(),
        ..PathArgs::default()
    }));
    let sprint = sevenz(&[("romfs/UI/a.bin", b"data")], |_| {});
    std::fs::write(src.path().join("Sprint Plus.7z"), &sprint).unwrap();
    let r = w.cli(Op::Import(PathArgs {
        path: src.path().join("Sprint Plus.7z").to_string_lossy().into_owned(),
        ..PathArgs::default()
    }));
    assert_eq!(r[0]["id"], "local/sprint-plus", "{r}");
    w.offer(
        5,
        "Hud",
        &[(7, "hud.zip", hud.clone()), (8, "other.zip", zip(&[("mod.toml", &manifest("o/x", "1.0.0"))]))],
    );
    w.offer(9, "Better Sprint", &[(11, "sprint.7z", sprint)]);
    let adopt = |id: &str, m: u64, file: u64| {
        w.op(Caller::Cli, Op::GamebananaAdopt(crate::ops::GamebananaAdopt { id: id.into(), mod_id: m, file }))
    };
    assert_eq!(adopt("mooki/hud", 5, 8).map_err(|e| e.code), Err("not_found".into()), "a file without it");
    assert_eq!(adopt("mooki/hud", 5, 99).map_err(|e| e.code), Err("not_found".into()), "no such file");
    assert_eq!(adopt("nobody/here", 5, 7).map_err(|e| e.code), Err("not_found".into()), "no such mod");
    let r = adopt("mooki/hud", 5, 7).expect("adopted");
    assert_eq!((&r["gamebanana"]["mod"], &r["gamebanana"]["file"]), (&json!(5), &json!(7)), "{r}");
    let e = w.profile().entry("mooki/hud").cloned().unwrap();
    assert_eq!(crate::gamebanana::Origin::of_entry(&e).unwrap().file_name, "hud.zip");
    // (the emulator mod: found at the file's root under its installed name)
    let r = adopt("local/sprint-plus", 9, 11).expect("adopted");
    assert_eq!(r["gamebanana"]["named"], "Sprint Plus", "{r}");
    // (the profile's copy changed: its files are not the file's)
    std::fs::write(dir.join("mods/mooki~hud/extra.txt"), "x").unwrap();
    assert_eq!(adopt("mooki/hud", 5, 7).map_err(|e| e.code), Err("hash_mismatch".into()));
}

#[test]
fn a_file_whose_mods_would_replace_one_is_refused_whole_before_any_is_written() {
    let w = World::new("gb-preflight");
    let a = zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]);
    let b = zip(&[("mod.toml", &manifest("mooki/b", "1.0.0"))]);
    let rar = rar4(&[RarEntry::file("pack/a.lsmod", &a), RarEntry::file("pack/b.lsmod", &b)]);
    w.offer(6, "Two", &[(8, "two.rar", rar)]);
    w.install(6, 8, Some("mooki/b"), false, &[]).expect("b alone");
    let e = w.install(6, 8, None, false, &[]).expect_err("b is there");
    assert_eq!(e.code, "refused", "{}", e.text);
    assert!(e.text.contains("mooki/b") && e.text.contains("nothing was written"), "{}", e.text);
    assert!(w.profile().entry("mooki/a").is_none(), "a was not installed before the refusal");
    // (the origin records the content hash it was checked to have)
    let o = crate::gamebanana::Origin::of_entry(w.profile().entry("mooki/b").unwrap()).unwrap();
    assert_eq!(o.sha256.len(), 64);
}

#[test]
fn adopt_refuses_a_mod_changed_while_its_file_was_read() {
    let w = World::new("gb-adopt-race");
    let dir = w.b.profile_dir.clone().unwrap();
    let src = crate::testing::Scratch::new("gb-adopt-race-src");
    let hud = zip(&[("Hud/mod.toml", &manifest("mooki/hud", "1.0.0"))]);
    std::fs::write(src.path().join("hud.zip"), &hud).unwrap();
    w.cli(Op::AddFile(PathArgs {
        path: src.path().join("hud.zip").to_string_lossy().into_owned(),
        ..PathArgs::default()
    }));
    w.offer(5, "Hud", &[(7, "hud.zip", hud)]);
    // (the profile's copy changed by another program while the file downloads)
    let changed = std::cell::Cell::new(false);
    let events = |e: crate::ops::Event| {
        if let crate::ops::Event::Progress { text, .. } = e
            && text.starts_with("downloading")
            && !changed.replace(true)
        {
            std::fs::write(dir.join("mods/mooki~hud/extra.txt"), "x").unwrap();
        }
    };
    let net: Rc<dyn crate::net::Net> = w.net.clone();
    let r = w.b.with(|cx| {
        let env = Env { cx, net, id: 7, events: &events, cancelled: &|| false };
        perform(
            Caller::Cli,
            Op::GamebananaAdopt(crate::ops::GamebananaAdopt { id: "mooki/hud".into(), mod_id: 5, file: 7 }),
            &env,
        )
    });
    assert!(changed.get(), "the download reported its progress");
    // (a change while it downloaded is no lasting refusal: its own code, which a client may try again)
    assert_eq!(r.map(|_| ()).map_err(|e| e.code), Err("content_changed".into()));
    assert!(crate::gamebanana::Origin::of_entry(w.profile().entry("mooki/hud").unwrap()).is_none());
}

#[test]
fn a_failure_after_some_mods_were_installed_returns_them_and_what_stopped() {
    let w = World::new("gb-partial");
    let a = zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]);
    let b = zip(&[("mod.toml", &manifest("mooki/b", "1.0.0"))]);
    let rar = rar4(&[RarEntry::file("pack/a.lsmod", &a), RarEntry::file("pack/b.lsmod", &b)]);
    w.offer(6, "Two", &[(8, "two.rar", rar)]);
    // (cancelled once the first mod's files are written beside their place: the second is not, the first is put in)
    let mods = w.b.profile_dir.clone().unwrap().join("mods");
    let events = |_| {};
    let cancelled = || {
        std::fs::read_dir(&mods).is_ok_and(|r| r.flatten().any(|e| e.file_name().to_string_lossy().contains("mooki~a")))
    };
    let net: Rc<dyn crate::net::Net> = w.net.clone();
    let r =
        w.b.with(|cx| {
            let env = Env { cx, net, id: 7, events: &events, cancelled: &cancelled };
            perform(
                Caller::Cli,
                Op::GamebananaInstall(GamebananaInstall {
                    mod_id: 6,
                    file: 8,
                    id: None,
                    plan: false,
                    replace: Replace::Unset,
                    sha256: Default::default(),
                }),
                &env,
            )
        })
        .expect("a result: one mod was installed");
    assert_eq!(r["mods"].as_array().unwrap().len(), 1, "{r}");
    assert_eq!(r["mods"][0]["id"], "mooki/a");
    assert_eq!((&r["failed"]["id"], &r["failed"]["code"]), (&json!("mooki/b"), &json!("cancelled")), "{r}");
    assert!(w.profile().entry("mooki/a").is_some() && w.profile().entry("mooki/b").is_none());
}

#[test]
fn replace_names_the_mods_it_may_replace_and_no_other() {
    let w = World::new("gb-replace-ids");
    let a = zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]);
    let b = zip(&[("mod.toml", &manifest("mooki/b", "1.0.0"))]);
    let rar = rar4(&[RarEntry::file("pack/a.lsmod", &a), RarEntry::file("pack/b.lsmod", &b)]);
    w.offer(6, "Two", &[(8, "two.rar", rar)]);
    w.install(6, 8, Some("mooki/a"), false, &[]).expect("a");
    // (the plan the player reviews: a replaced, b new)
    let plan = w.install(6, 8, None, true, &[]).expect("a plan");
    let replaces: Vec<(&str, bool)> =
        plan["mods"].as_array().unwrap().iter().map(|m| (m["id"].as_str().unwrap(), m["replaces"] == true)).collect();
    assert_eq!(replaces, [("mooki/a", true), ("mooki/b", false)], "{plan}");
    // (b installed by something else while the plan is open: confirming with a alone is refused, naming b)
    w.install(6, 8, Some("mooki/b"), false, &[]).expect("b elsewhere");
    let e = w.install(6, 8, None, false, &["mooki/a"]).expect_err("b not named");
    assert_eq!(e.code, "refused", "{}", e.text);
    assert!(
        e.text.contains("mooki/b") && e.text.contains("--replace mooki/b") && !e.text.starts_with("mooki/a"),
        "{}",
        e.text
    );
    w.install(6, 8, None, false, &["mooki/a", "mooki/b"]).expect("both named");
    // (`true`, the released launcher's: any)
    let any: GamebananaInstall = serde_json::from_value(json!({"mod": 1, "file": 2, "replace": true})).unwrap();
    assert_eq!(any.replace, Replace::Any);
}

#[test]
fn an_install_holds_the_profiles_lock_from_its_last_check_to_each_mods_entry_and_origin() {
    let w = World::new("gb-held");
    let dir = w.b.profile_dir.clone().unwrap();
    let a = zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]);
    let sprint = sevenz(&[("romfs/UI/a.bin", b"data")], |_| {});
    w.offer(6, "Two", &[(8, "a.zip", a)]);
    w.offer(9, "Better Sprint", &[(11, "sprint.7z", sprint)]);
    // (each mod's files put in and its entry written: another program can't take the lock from the last check to
    // then, and the entry already carries its origin)
    let seen = std::cell::RefCell::new(Vec::new());
    let events = |e: crate::ops::Event| {
        if matches!(e, crate::ops::Event::ProfileChanged { .. }) {
            let free = crate::profile::EditGuard::take(&dir, std::time::Duration::ZERO).is_ok();
            let p = Profile::read(&dir).unwrap();
            let origins = p.mods().iter().filter(|e| crate::gamebanana::Origin::of_entry(e).is_some()).count();
            seen.borrow_mut().push((free, origins));
        }
    };
    let install = |m: u64, file: u64| {
        let net: Rc<dyn crate::net::Net> = w.net.clone();
        w.b.with(|cx| {
            let env = Env { cx, net, id: 7, events: &events, cancelled: &|| false };
            let op = GamebananaInstall {
                mod_id: m,
                file,
                id: None,
                plan: false,
                replace: Replace::Unset,
                sha256: Default::default(),
            };
            perform(Caller::Cli, Op::GamebananaInstall(op), &env)
        })
    };
    install(6, 8).expect("a Longshot mod");
    install(9, 11).expect("an emulator mod");
    assert_eq!(*seen.borrow(), [(false, 1), (false, 2)]);
    // (a plain add and import hold it too)
    seen.borrow_mut().clear();
    let src = crate::testing::Scratch::new("gb-held-src");
    src.write("Grass/romfs/a.bin", "a");
    src.write("Own/mod.toml", manifest("me/own", "1.0.0"));
    let net: Rc<dyn crate::net::Net> = w.net.clone();
    w.b.with(|cx| {
        let env = Env { cx, net, id: 7, events: &events, cancelled: &|| false };
        let path = |p: &str| src.path().join(p).to_string_lossy().into_owned();
        perform(Caller::Cli, Op::Import(PathArgs { path: path("Grass"), ..PathArgs::default() }), &env).unwrap();
        perform(Caller::Cli, Op::AddFile(PathArgs { path: path("Own"), ..PathArgs::default() }), &env).unwrap();
    });
    assert_eq!(seen.borrow().iter().map(|s| s.0).collect::<Vec<_>>(), [false, false]);
    assert!(crate::profile::EditGuard::take(&dir, std::time::Duration::ZERO).is_ok(), "let go after");
}

#[test]
fn a_plan_is_whole_or_an_error_whenever_it_stops() {
    let w = World::new("gb-plan-whole");
    let a = zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]);
    let b = zip(&[("mod.toml", &manifest("mooki/b", "1.0.0"))]);
    let rar = rar4(&[RarEntry::file("pack/a.lsmod", &a), RarEntry::file("pack/b.lsmod", &b)]);
    w.offer(6, "Two", &[(8, "two.rar", rar)]);
    // (cancelled at each point in turn: never a plan of some of the file's mods)
    let mut stopped = 0;
    for at in 1..=200u32 {
        let asked = std::cell::Cell::new(0u32);
        let cancelled = || {
            asked.set(asked.get() + 1);
            asked.get() >= at
        };
        let net: Rc<dyn crate::net::Net> = w.net.clone();
        let r = w.b.with(|cx| {
            let env = Env { cx, net, id: 7, events: &|_| {}, cancelled: &cancelled };
            let op = GamebananaInstall {
                mod_id: 6,
                file: 8,
                id: None,
                plan: true,
                replace: Replace::Unset,
                sha256: Default::default(),
            };
            perform(Caller::Cli, Op::GamebananaInstall(op), &env)
        });
        match r {
            Ok(v) => {
                assert_eq!(v["mods"].as_array().unwrap().len(), 2, "at {at}: {v}");
                assert!(v.get("failed").is_none(), "at {at}: {v}");
                break;
            }
            Err(e) => {
                assert_eq!(e.code, "cancelled", "at {at}: {}", e.text);
                stopped += 1;
            }
        }
    }
    assert!(stopped > 0, "some points cancelled it");
    // (and uncancelled, the whole plan: both rows)
    let plan = w.install(6, 8, None, true, &[]).expect("a plan");
    let ids: Vec<&str> = plan["mods"].as_array().unwrap().iter().map(|m| m["id"].as_str().unwrap()).collect();
    assert_eq!(ids, ["mooki/a", "mooki/b"], "{plan}");
    assert!(plan.get("failed").is_none(), "{plan}");
}

#[test]
fn an_update_of_a_root_emulator_mod_keeps_the_name_it_was_installed_under() {
    let w = World::new("gb-root-name");
    let src = crate::testing::Scratch::new("gb-root-name-src");
    // (an old launcher's install: the file imported under its zip's name, then adopted)
    let old = zip(&[("romfs/UI/a.bin", b"one")]);
    std::fs::write(src.path().join("l3-sprint-9a1b2.zip"), &old).unwrap();
    let r = w.cli(Op::Import(PathArgs {
        path: src.path().join("l3-sprint-9a1b2.zip").to_string_lossy().into_owned(),
        ..PathArgs::default()
    }));
    assert_eq!(r[0]["id"], "local/l3-sprint-9a1b2", "{r}");
    w.offer(9, "L3 Sprint Toggle", &[(11, "l3_sprint_9a1b2.zip", old)]);
    w.cli(Op::GamebananaAdopt(crate::ops::GamebananaAdopt { id: "local/l3-sprint-9a1b2".into(), mod_id: 9, file: 11 }));
    // (a new upload of the same file, and the GameBanana mod renamed: the update replaces the installed mod)
    let new = zip(&[("romfs/UI/a.bin", b"two")]);
    w.offer(9, "L3 Sprint (renamed)", &[(12, "l3_sprint_c0ffe.zip", new)]);
    let plan = w.install(9, 12, None, true, &[]).expect("a plan");
    assert_eq!(
        (&plan["mods"][0]["id"], &plan["mods"][0]["replaces"]),
        (&json!("local/l3-sprint-9a1b2"), &json!(true)),
        "{plan}"
    );
    w.install(9, 12, None, false, &["local/l3-sprint-9a1b2"]).expect("updated");
    let p = w.profile();
    let ids: Vec<String> = p.mods().iter().map(|e| e.id()).collect();
    assert_eq!(ids, ["local/l3-sprint-9a1b2"], "no second copy");
    let o = crate::gamebanana::Origin::of_entry(p.entry("local/l3-sprint-9a1b2").unwrap()).unwrap();
    assert_eq!((o.file, o.named.as_deref()), (12, Some("l3-sprint-9a1b2")));
    // (another upload of a different file of the mod is a mod of its own: named after the GameBanana mod)
    w.offer(9, "L3 Sprint (renamed)", &[(13, "l3_sprint_hold_aaaaa.zip", zip(&[("romfs/UI/b.bin", b"b")]))]);
    let other = w.install(9, 13, None, true, &[]).expect("a plan");
    assert_eq!(
        (&other["mods"][0]["id"], &other["mods"][0]["replaces"]),
        (&json!("local/l3-sprint-renamed"), &json!(false)),
        "{other}"
    );
}

#[test]
fn an_install_given_the_plans_hashes_refuses_a_file_changed_since() {
    let w = World::new("gb-expect");
    w.offer(6, "Two", &[(8, "a.zip", zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]))]);
    let plan = w.install(6, 8, None, true, &[]).expect("a plan");
    let old = plan["mods"][0]["sha256"].as_str().unwrap().to_owned();
    // (the file changed on GameBanana since the plan: the same id, other bytes)
    w.offer(6, "Two", &[(8, "a.zip", zip(&[("mod.toml", &manifest("mooki/a", "1.0.10"))]))]);
    let with = |sha: &[(&str, &str)]| {
        let sha256 = sha.iter().map(|(i, h)| ((*i).to_owned(), (*h).to_owned())).collect();
        let op = GamebananaInstall { mod_id: 6, file: 8, id: None, plan: false, replace: Replace::Unset, sha256 };
        w.op(Caller::Cli, Op::GamebananaInstall(op))
    };
    for sha in [
        vec![("mooki/a", old.as_str())],
        vec![("mooki/b", old.as_str())],
        vec![("mooki/a", old.as_str()), ("mooki/b", old.as_str())],
    ] {
        let e = with(&sha).unwrap_err();
        assert_eq!(e.code, "content_changed", "{sha:?}: {}", e.text);
        assert!(w.profile().entry("mooki/a").is_none(), "nothing written");
    }
    let now = w.install(6, 8, None, true, &[]).expect("a plan")["mods"][0]["sha256"].as_str().unwrap().to_owned();
    assert_ne!(now, old);
    let r = with(&[("mooki/a", now.as_str())]).expect("as planned");
    assert_eq!(r["mods"][0]["sha256"], json!(now));
}

#[test]
fn a_root_mods_name_is_cut_on_a_character_and_one_in_another_script_gets_an_id_of_its_own() {
    let w = World::new("gb-root-names");
    let long = format!("Sprint {}", "\u{c4}".repeat(70));
    w.offer(9, &long, &[(11, "s.7z", sevenz(&[("romfs/UI/a.bin", b"a")], |_| {}))]);
    assert_eq!(w.install(9, 11, None, true, &[]).expect("a plan")["mods"][0]["id"], "local/sprint");
    let r = w.install(9, 11, None, false, &[]).expect("installed");
    let o = &r["mods"][0]["gamebanana"];
    let named = o["named"].as_str().unwrap();
    assert!(named.len() <= 128 && named.starts_with("Sprint \u{c4}"), "{named}");
    // (no letter or digit an id takes: its id is made of GameBanana's, never local/mod)
    w.offer(
        10,
        "\u{30b9}\u{30d7}\u{30ea}\u{30f3}\u{30c8}",
        &[(12, "t.7z", sevenz(&[("romfs/UI/b.bin", b"b")], |_| {}))],
    );
    let plan = w.install(10, 12, None, true, &[]).expect("a plan");
    assert_eq!(plan["mods"][0]["id"], "local/gb-10", "{plan}");
    w.install(10, 12, None, false, &[]).expect("installed");
    assert!(w.profile().entry("local/gb-10").is_some());
}

#[test]
fn kept_downloads_past_their_time_go_with_the_stores_collect_and_all_when_gamebanana_is_off() {
    let w = World::new("gb-sweep");
    w.offer(6, "Two", &[(8, "a.zip", zip(&[("mod.toml", &manifest("mooki/a", "1.0.0"))]))]);
    let kept = w.b.with(|cx| cx.cache_dir.join("mods").join("gamebanana-downloads"));
    let count = || std::fs::read_dir(&kept).map_or(0, |r| r.count());
    w.install(6, 8, None, true, &[]).expect("a plan");
    assert_eq!(count(), 1, "a plan keeps its download");
    w.cli(Op::StoreGc(crate::ops::GcArgs { dry_run: false }));
    assert_eq!(count(), 1, "not past its time");
    for e in std::fs::read_dir(&kept).unwrap().flatten() {
        let f = std::fs::File::options().write(true).open(e.path()).unwrap();
        f.set_modified(std::time::SystemTime::now() - super::KEPT_FOR - std::time::Duration::from_secs(60)).unwrap();
    }
    w.cli(Op::StoreGc(crate::ops::GcArgs { dry_run: false }));
    assert_eq!(count(), 0, "past its time");
    w.install(6, 8, None, true, &[]).expect("a plan");
    w.cli(Op::Gamebanana(GamebananaSwitch { on: Some(false) }));
    assert_eq!(count(), 0, "off: none kept");
    // (an adopt keeps none)
    w.cli(Op::Gamebanana(GamebananaSwitch { on: Some(true) }));
    w.install(6, 8, None, false, &[]).expect("installed");
    w.cli(Op::GamebananaAdopt(crate::ops::GamebananaAdopt { id: "mooki/a".into(), mod_id: 6, file: 8 }));
    assert_eq!(count(), 0, "an install takes none, an adopt keeps none");
}

/// The old launcher's import of a GameBanana file: `import <stem>.zip --name=<stem>` (GameBanana's `_xxxxx` suffix
/// and all), its one mod at the zip's root or in a folder (`atmosphere/contents/<title>/romfs`). Adopted, it is found
/// under that name; updated, the new upload replaces it in place.
#[test]
fn an_old_launchers_import_under_the_zips_name_is_adopted_and_updated_in_place() {
    for (k, top) in ["", "atmosphere/contents/0100000000010000/"].into_iter().enumerate() {
        let w = World::new(&format!("gb-old-import-{k}"));
        let src = crate::testing::Scratch::new(&format!("gb-old-import-src-{k}"));
        let one = zip(&[(&format!("{top}romfs/Actor/guard.bin"), b"one"), (&format!("{top}readme.txt"), b"hi")]);
        let stem = "hero_manual_guarding_lb_35db6";
        let path = src.path().join(format!("{stem}.zip"));
        std::fs::write(&path, &one).unwrap();
        let r = w.cli(Op::Import(PathArgs {
            path: path.to_string_lossy().into_owned(),
            name: Some(stem.to_owned()),
            ..PathArgs::default()
        }));
        let id = format!("local/{stem}");
        assert_eq!(r[0]["id"], json!(id), "{r}");
        let hash = r[0]["sha256"].clone();
        w.offer(746, "Manual Guarding (LB)", &[(1927, &format!("{stem}.zip"), one)]);
        let a = w.cli(Op::GamebananaAdopt(crate::ops::GamebananaAdopt { id: id.clone(), mod_id: 746, file: 1927 }));
        assert_eq!((&a["gamebanana"]["named"], &a["gamebanana"]["sha256"]), (&json!(stem), &hash), "{top}: {a}");
        // (a new upload of the same file: its plan replaces the import, and the install does it in place)
        let two = zip(&[(&format!("{top}romfs/Actor/guard.bin"), b"two")]);
        w.offer(746, "Manual Guarding (LB)", &[(1931, "hero_manual_guarding_lb_c0ffe.zip", two)]);
        let plan = w.install(746, 1931, None, true, &[]).expect("a plan");
        assert_eq!((&plan["mods"][0]["id"], &plan["mods"][0]["replaces"]), (&json!(id), &json!(true)), "{top}: {plan}");
        w.install(746, 1931, None, false, &[&id]).expect("updated");
        let ids: Vec<String> = w.profile().mods().iter().map(|e| e.id()).collect();
        assert_eq!(ids, std::slice::from_ref(&id), "{top}: replaced in place");
        let o = crate::gamebanana::Origin::of_entry(w.profile().entry(&id).unwrap()).unwrap();
        assert_eq!((o.file, o.named.as_deref()), (1931, Some(stem)));
    }
}

/// A file of several emulator mods (one at its root, a patch set beside it): the saved name names the root one alone,
/// the set keeps its folder's. After GameBanana's title changes, an update replaces both in place and a pack's pin
/// (its name the root one's) still finds its mod.
#[test]
fn a_root_mod_beside_a_patch_set_keeps_its_saved_name_after_a_title_change() {
    let w = World::new("gb-root-and-set");
    let files = |v: &[u8]| zip(&[("romfs/UI/a.bin", v), ("atmosphere/exefs_patches/fps/e0.ips", b"PATCHEOF")]);
    w.offer(9, "Sprint", &[(11, "sprint_aaaaa.zip", files(b"one"))]);
    let r = w.install(9, 11, None, false, &[]).expect("installed");
    let mut ids: Vec<String> =
        r["mods"].as_array().unwrap().iter().map(|m| m["id"].as_str().unwrap().to_owned()).collect();
    ids.sort();
    assert_eq!(ids, ["local/fps", "local/sprint"], "{r}");
    let root_hash = w.profile().entry("local/sprint").and_then(crate::gamebanana::Origin::of_entry).unwrap().sha256;
    // (renamed on GameBanana, a new upload)
    w.offer(9, "Sprint Deluxe", &[(12, "sprint_bbbbb.zip", files(b"two")), (11, "sprint_aaaaa.zip", files(b"one"))]);
    let plan = w.install(9, 12, None, true, &[]).expect("a plan");
    let rows: Vec<(&str, bool)> =
        plan["mods"].as_array().unwrap().iter().map(|m| (m["id"].as_str().unwrap(), m["replaces"] == true)).collect();
    assert!(rows.contains(&("local/sprint", true)) && rows.contains(&("local/fps", true)), "{plan}");
    // (a pack's pin of the root mod, named as it was saved, is still found in the old file)
    let pinned = w.b.with(|cx| {
        let net: Rc<dyn crate::net::Net> = w.net.clone();
        let env = Env { cx, net, id: 1, events: &|_| {}, cancelled: &|| false };
        super::pinned_files(&env, "local/sprint", &root_hash, (9, 11, Some("Sprint"))).map(|p| p.dir.is_dir())
    });
    assert_eq!(pinned.map_err(|e| e.text), Ok(true));
    w.install(9, 12, None, false, &["local/sprint", "local/fps"]).expect("updated");
    let mut ids: Vec<String> = w.profile().mods().iter().map(|e| e.id()).collect();
    ids.sort();
    assert_eq!(ids, ["local/fps", "local/sprint"], "replaced in place, no second copy");
}
