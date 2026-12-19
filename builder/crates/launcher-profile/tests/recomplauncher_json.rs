//! recomplauncher.json, RecompLauncher's profile of Longshot: it parses, every settings key is a row of the in-game menu
//! (a mod's declaration, its values ones the setting takes), its steps are longshot-builder's (the release's one
//! program, Longshot.exe or Longshot, builds builds/default for the profile {install}/profile with RecompLauncher's
//! output, and is what players start), the game reads the player's .nup where it is, and the saves are the save
//! folders. (That longshot-builder takes the step's command line: its recomplauncher_s_build_step_is_a_command_line_it_takes.)
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..")
}

fn read(rel: &str) -> String {
    std::fs::read_to_string(root().join(rel)).unwrap_or_else(|e| panic!("{rel}: {e}"))
}

fn manifest() -> Value {
    serde_json::from_str(&read("recomplauncher.json")).expect("recomplauncher.json parses")
}

fn strs(v: &Value) -> Vec<&str> {
    v.as_array().expect("a list").iter().map(|x| x.as_str().expect("a text")).collect()
}

/// {id: setting} of every mod's settings (game/mods/*/mod.toml).
fn decls() -> BTreeMap<String, toml::Value> {
    let mut folders: Vec<PathBuf> = std::fs::read_dir(root().join("game/mods"))
        .unwrap()
        .flatten()
        .map(|e| e.path().join("mod.toml"))
        .filter(|p| p.is_file())
        .collect();
    folders.sort();
    let mut out = BTreeMap::new();
    for f in folders {
        let text = std::fs::read_to_string(&f).unwrap();
        let m: toml::Value =
            toml::from_str(text.trim_start_matches('\u{feff}')).unwrap_or_else(|e| panic!("{}: {e}", f.display()));
        for s in m.get("settings").and_then(|s| s.as_array()).into_iter().flatten() {
            out.insert(s["id"].as_str().unwrap().to_owned(), s.clone());
        }
    }
    out
}

fn index_after<'a>(args: &'a [&'a str], flag: &str) -> &'a str {
    args[args.iter().position(|a| *a == flag).unwrap_or_else(|| panic!("no {flag}")) + 1]
}

#[test]
fn settings_are_menu_rows() {
    let manifest = manifest();
    assert_eq!(manifest["format"], 1);
    // (#2434 f: every row of the menu is a mod's declaration, its key the setting's id)
    let decls = decls();
    let settings = manifest["settings"].as_array().unwrap();
    let keys: BTreeSet<&str> = settings
        .iter()
        .flat_map(|s| s["choices"].as_array().unwrap())
        .flat_map(|c| c["set"].as_object().unwrap().keys().map(String::as_str))
        .collect();
    assert!(!keys.is_empty());
    let unknown: Vec<&&str> = keys.iter().filter(|k| !decls.contains_key(**k)).collect();
    assert!(unknown.is_empty(), "{unknown:?}");
    // (each value one its setting takes: a choice's index, a toggle's 0 or 1, a slider's number in its range, a size as
    // WxH; and each default the setting's own)
    let codec = |d: &toml::Value| d.get("codec").and_then(|c| c.as_str()).map(str::to_owned);
    let check = |key: &str, text: &str| {
        let d = &decls[key];
        if codec(d).as_deref() == Some("size") {
            let ok = text
                .split_once('x')
                .is_some_and(|(w, h)| [w, h].iter().all(|p| !p.is_empty() && p.bytes().all(|b| b.is_ascii_digit())));
            assert!(ok, "{key}: {text}");
            return;
        }
        let n: i64 = text.parse().unwrap_or_else(|_| panic!("{key}: {text}"));
        if codec(d).as_deref() == Some("upscaler") {
            assert!((0..11).contains(&n), "{key}");
            return;
        }
        if codec(d).as_deref() == Some("resolution") {
            // (launcher.ini keeps legacy resolution ids 0..=9: 0 Dynamic, 1=100%, 2=75%, 3=67%, 4=50%, 5=58%, 6=33%, 7=42%, 8=83%, 9=92%)
            assert!((0..10).contains(&n), "{key}");
            return;
        }
        match d["type"].as_str().unwrap() {
            "toggle" => assert!(n == 0 || n == 1, "{key}"),
            "choice" if d.get("choicesFrom").is_none() => {
                assert!((0..d["options"].as_array().unwrap().len() as i64).contains(&n), "{key}")
            }
            "slider" => {
                let num = |v: &toml::Value| v.as_float().or_else(|| v.as_integer().map(|i| i as f64)).unwrap();
                assert!(num(&d["min"]) <= n as f64 && n as f64 <= num(&d["max"]), "{key}");
            }
            _ => {}
        }
    };
    for setting in settings {
        for choice in setting["choices"].as_array().unwrap() {
            for (key, text) in choice["set"].as_object().unwrap() {
                check(key, text.as_str().unwrap());
            }
        }
        for (key, text) in setting.get("defaults").and_then(Value::as_object).into_iter().flatten() {
            let d = decls.get(key).unwrap_or_else(|| panic!("{}: {key}", setting["id"]));
            if codec(d).as_deref() == Some("resolution") {
                // (the launcher's default is legacy Dynamic (0), as the graphics mod's Dynamic resolution default)
                assert_eq!(
                    text.as_str().unwrap().parse::<i64>().unwrap(),
                    0,
                    "{key}: the launcher's default must be legacy Dynamic (0)"
                );
            } else if codec(d).as_deref() == Some("upscaler") {
                assert_eq!(
                    text.as_str().unwrap().parse::<i64>().unwrap(),
                    0,
                    "{key}: the launcher's default must be legacy Game's own (0)"
                );
            } else if codec(d).as_deref() != Some("size") {
                // (Python's int() of the declaration's default: a number, a bool or a number's text)
                let default = d.get("default").map_or(0, |v| {
                    v.as_integer()
                        .or_else(|| v.as_bool().map(i64::from))
                        .or_else(|| v.as_float().map(|f| f as i64))
                        .or_else(|| v.as_str().and_then(|t| t.trim().parse().ok()))
                        .unwrap_or_else(|| panic!("{key}: default {v}"))
                });
                assert_eq!(text.as_str().unwrap().parse::<i64>().unwrap(), default, "{key}");
            }
        }
    }
    // (Compile shaders is the build's, never a setting: prepare's --compile-shaders, its option ticked or not)
    assert!(!keys.contains("compile_shaders"));
    let prepare = &manifest["prepare"];
    let args = strs(&prepare["args"]);
    assert_eq!(&args[args.len() - 2..], ["--compile-shaders", "most"]);
    let shaders: Vec<(Vec<&str>, &Value)> = prepare["options"]
        .as_array()
        .unwrap()
        .iter()
        .filter(|o| o["args"][0] == "--compile-shaders")
        .map(|o| (strs(&o["args"]), &o["default"]))
        .collect();
    assert_eq!(shaders, vec![(vec!["--compile-shaders", "all"], &json!(false))]);
}

#[test]
fn settings_are_written_where_the_game_reads_them() {
    // (#2822 review B17: RecompLauncher edits ini and TOML line by line and cannot address settings.toml's tables, so it
    // writes its own file of the old lines, launcher.ini, which the game reads over settings.toml at each start)
    let manifest = manifest();
    assert_eq!(
        manifest["config"],
        json!([{"id": "main", "format": "ini", "file": [{"path": "{install}/profile/settings/launcher.ini"}]}])
    );
    assert!(manifest["settings"].as_array().unwrap().iter().all(|s| s.get("in").is_none_or(|i| i == "main")));
    assert!(read("builder/crates/launcher-profile/src/lib.rs").contains(r#"SETTINGS_LAUNCHER: &str = "launcher.ini""#));
    assert!(read("game/crates/longshot-game/src/settings_file.rs").contains(r#"LAUNCHER_FILE: &str = "launcher.ini""#));
    assert!(read("game/crates/longshot-game/src/settings_now.rs").contains("doc.read_launcher();"));
    // (the folder is there before the first start: build --profile makes it)
    assert!(read("builder/crates/longshot-builder/src/play.rs").contains(r#"create_dir_all(dir.join("settings"))"#));
}

#[test]
fn builds_into_the_launcher_s_game_folder() {
    // (RecompLauncher issue 215: without --out the build went to ~/Games/Longshot, not the drive the player installed
    // to. The install folder is the version folder: the program and the game folder builds/default it plays, beside it)
    let manifest = manifest();
    let prepare = strs(&manifest["prepare"]["args"]);
    assert_eq!(index_after(&prepare, "--profile"), "{install}/profile");
    assert!(!prepare.contains(&"--out"));
    let (out, profile) = ("{install}/builds/default", "{install}/profile");
    let play = read("builder/crates/build-driver/src/play.rs");
    let krate = read("builder/crates/launcher-profile/src/lib.rs");
    // (the folders' names are game_files::code_mods', the one rule the play and the tools take; play.rs uses them)
    let code_mods = read("builder/crates/game-files/src/code_mods.rs");
    for c in [r#"BUILDS: &str = "builds""#, r#"DEFAULT_BUILD: &str = "default""#] {
        assert!(code_mods.contains(c), "{c}");
    }
    assert!(play.contains("pub use game_files::code_mods::{BUILDS, DEFAULT_BUILD"));
    for c in [r#"SAVES: &str = "saves""#, r#"SETTINGS_DIR: &str = "settings""#, r#"SETTINGS: &str = "settings.toml""#] {
        assert!(krate.contains(c), "{c}");
    }
    // (Play starts the release's program for the same profile, which updates that folder and starts the game it holds)
    assert_eq!(manifest["start"]["program"], json!(["Longshot.exe", "Longshot"]));
    assert_eq!(manifest["start"]["args"], json!(["--profile", "{install}/profile"]));
    assert_eq!(manifest["folders"]["game"][0]["path"], out);
    assert!(strs(&manifest["saves"]).contains(&format!("{profile}/saves/save").as_str()));
    assert!(!manifest.to_string().contains("{home}/Games"));
}

#[test]
fn saves_are_the_save_folders_on_both_systems() {
    // (RecompLauncher's backups and cloud saves copy what "saves" names: the profile's saves/save, and the places a
    // game started by itself kept its saves and its mouse's sensitivity; never the whole data folder, which also holds
    // the builder, the launcher, NVIDIA's DLSS files, the NFC tags and the save backups)
    let manifest = manifest();
    let (profile, linux, roaming) = ("{install}/profile/saves", "{local}/longshot", "{config}/Longshot");
    assert_eq!(
        manifest["saves"],
        json!([
            format!("{profile}/save"),
            "{config}/Longshot/saves/save".to_string(),
            format!("{linux}/save"),
            format!("{linux}/mouse_sens.txt"),
            format!("{roaming}/save"),
            format!("{roaming}/mouse_sens.txt")
        ])
    );
    assert!(read("host/nn_fs.c").contains(r#""%s\\save\\%016llx%016llx""#));
    let chooser = read("builder/crates/build-core/src/user_folder.rs");
    for s in [r#"let old = game.join("user");"#, r#"Some(data.join("longshot"))"#, r#"a.join("Longshot")"#] {
        assert!(chooser.contains(s), "{s}");
    }
    assert!(read("host/nn_hid.c").contains(r#""%s/mouse_sens.txt", hos_user_dir"#));
}

#[test]
fn old_save_copies_go_back_where_they_came_from() {
    // (RecompLauncher restores a copy made before a move at the same place in the list only when the list keeps its
    // length; the list before the instance had another, so each old copy goes back into the folders it names)
    let before = ["{local}/longshot", "{install}/Longshot/user"];
    assert_ne!(manifest()["saves"].as_array().unwrap().len(), before.len());
}

#[test]
fn the_saves_button_opens_the_save_folder_there_is() {
    let manifest = manifest();
    let places = manifest["folders"]["saves"].as_array().unwrap();
    let ifs: Vec<&Value> = places[..4].iter().map(|p| &p["if"]).collect();
    let paths: Vec<&Value> = places[..4].iter().map(|p| &p["path"]).collect();
    assert_eq!(ifs, paths);
    let all: Vec<&str> = places.iter().map(|p| p["path"].as_str().unwrap()).collect();
    assert_eq!(
        all,
        [
            "{install}/profile/saves/save",
            "{config}/Longshot/saves/save",
            "{local}/longshot/save",
            "{config}/Longshot/save",
            "{config}/Longshot/saves"
        ]
    );
}

#[test]
fn longshot_builder_builds_it() {
    let manifest = manifest();
    let prepare = &manifest["prepare"];
    assert_eq!(prepare["program"], json!(["Longshot.exe", "Longshot"]));
    let args = strs(&prepare["args"]);
    assert_eq!(args[0], "build");
    assert_eq!(index_after(&args, "--profile"), "{install}/profile");
    assert_eq!(index_after(&args, "--output"), "recomplauncher");
    assert_eq!(index_after(&args, "--game"), "{input:game}");
    let main = read("builder/crates/longshot-builder/src/main.rs");
    let output = read("builder/crates/build-driver/src/modhook.rs");
    assert!(output.contains(r#""recomplauncher" => Ok(Output::RecompLauncher)"#));
    assert!(output.contains("Output::RecompLauncher => Format::Lines"));
    assert!(main.contains(r#""--output" => a.output = Some(output::Output::parse"#));
    let report = read("builder/crates/build-core/src/report.rs");
    assert!(report.contains(r#"format!("progress {:.3} {text}""#));
    assert!(report.contains(r#"format!("error {}""#));
    // (nothing of the old builder: its --cli and --prepare, make_game.py's options, the AppImage, its tools)
    let text = manifest.to_string();
    for old in ["--cli", "--prepare", "--fetch-", "--accept-nvidia", "AppImage", "LongshotBuilder", "make_game"] {
        assert!(!text.contains(old), "{old}");
    }
    // (each tick but Compile all shaders adds an upscaler and the license it is fetched under)
    for option in prepare["options"].as_array().unwrap() {
        if option["id"] == "all_shaders" {
            continue;
        }
        let a = strs(&option["args"]);
        let even: Vec<&str> = a.iter().step_by(2).copied().collect();
        assert_eq!(even, ["--upscaler", "--accept-licenses"], "{}", option["id"]);
        assert!(["dlss", "fsr4", "xess"].contains(&a[1]));
        assert!(["nvidia", "amd", "intel"].contains(&a[3]));
    }
}

#[test]
fn one_program_players_start() {
    // (RecompLauncher's "Recomp Standards": one program, the one players start, never named builder; on Linux not
    // "Longshot"'s game folder's name beside it)
    let manifest = manifest();
    let (start, prepare) = (strs(&manifest["start"]["program"]), strs(&manifest["prepare"]["program"]));
    assert_eq!(start, prepare);
    let game = manifest["folders"]["game"][0]["path"].as_str().unwrap().rsplit_once('/').unwrap().1;
    for name in &start {
        assert!(!name.contains('/'));
        assert!(!name.to_lowercase().contains("builder"));
        assert_ne!(*name, game);
    }
    let names = read("builder/crates/build-driver/src/play.rs");
    assert!(names.contains(&format!(r#"pub const NAMES: [&str; 2] = ["{}", "{}"];"#, start[0], start[1])));
    let play = read("builder/crates/longshot-builder/src/play.rs");
    assert!(play.contains("pub use build_driver::play::NAMES;"));
    // (the old Linux name lives with the release's folder layout now)
    assert!(play.contains("pub use release::OLD_LINUX_NAME;"));
    assert!(
        read("builder/crates/release/src/lib.rs").contains(r#"pub const OLD_LINUX_NAME: &str = "Longshot.x86_64";"#)
    );
    // (its exit statuses, explained: never built, a build, update or start that failed, with its log, and the profile in
    // use by another start)
    let codes = manifest["exit_codes"].as_object().unwrap();
    assert!(play.contains("pub const NOT_BUILT: i32 = 120;"));
    assert!(play.contains("pub const FAILED: i32 = 121;"));
    assert!(read("builder/crates/longshot-builder/src/single.rs").contains("pub const IN_USE: i32 = 123;"));
    assert_eq!(codes.keys().map(String::as_str).collect::<BTreeSet<_>>(), BTreeSet::from(["120", "121", "123"]));
    assert!(codes["123"].as_str().unwrap().contains("already running"));
    assert!(play.contains(r#"pub const LOG: &str = "logs/longshot_update.log";"#));
    assert!(codes["121"].as_str().unwrap().contains("builds/default/logs/longshot_update.log"));
    assert_eq!(manifest["folders"]["logs"], json!([{"path": "{install}/builds/default/logs"}]));
}

#[test]
fn the_game_reads_the_copy_where_it_is() {
    // (longshot-builder keeps no copy of the game files: the game reads the .nup in place. No keeps_copy)
    let manifest = manifest();
    assert!(!manifest["prepare"].get("keeps_copy").and_then(Value::as_bool).unwrap_or(false));
    assert!(manifest["inputs"][0]["label"].as_str().unwrap().contains("keep it there"));
}

#[test]
fn the_work_folder_is_the_builder_s_own() {
    // (no --work: longshot-builder's per-user cache, with the stores every game folder on the PC shares)
    let args = strs(&manifest()["prepare"]["args"]).into_iter().map(str::to_owned).collect::<Vec<_>>();
    assert!(!args.iter().any(|a| a == "--work" || a == "--store"));
}

#[test]
fn a_finished_build_is_told_by_its_record() {
    let manifest = manifest();
    let out = manifest["folders"]["game"][0]["path"].as_str().unwrap();
    assert_eq!(manifest["prepare"]["done"], json!([format!("{out}/longshot_build.json")]));
    assert!(
        read("builder/crates/build-driver/src/folder.rs")
            .contains(r#"pub const RECORD_FILE: &str = "longshot_build.json";"#)
    );
}

#[test]
fn the_copy_is_the_input_game() {
    // (RecompLauncher's named input game: the .nup or the extracted folder, refused when its build ID isn't Longshot's)
    let manifest = manifest();
    assert!(manifest.get("game").is_none());
    let copy = &manifest["inputs"][0];
    assert_eq!((&copy["id"], &copy["role"]), (&json!("game"), &json!("game")));
    let types: Vec<&Value> = copy["formats"].as_array().unwrap().iter().map(|f| &f["type"]).collect();
    assert_eq!(types, [&json!("file"), &json!("folder")]);
    assert_eq!(copy["check"], json!({"nup_build_id": "e0f3ccfa"}));
}

#[test]
fn a_release_asks_for_a_new_build_by_itself() {
    // (RecompLauncher builds the game again whenever the release it installed changes: no prepare.version, no timeout)
    let prepare = &manifest()["prepare"];
    assert!(prepare.get("version").is_none());
    assert!(prepare.get("timeout").is_none());
}

#[test]
fn no_repository_it_cannot_read() {
    // (RecompLauncher's "repo" is a GitHub owner/name, and Longshot's releases are on git.magicbean.dev: none is named)
    assert!(manifest().get("repo").is_none());
}
