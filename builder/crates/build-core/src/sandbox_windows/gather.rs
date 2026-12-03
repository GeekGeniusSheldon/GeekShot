//! What the plan is made from, found on the PC for a game started as a command ([`plan_for`]), and the files and
//! folders the game would make at its start made first (the plan's grants name them). Ported from host/sandbox_windows.c's
//! plan-only run (the plan-only run that was and the game's start before it: host/hos_main.c `user_dir_early`,
//! host/options_path.c `hos_options_choose`, host/nn_fs.c `hos_save_dir_choose`), which the builder no longer runs: the
//! builder works the plan out itself, as the game would have, from the game's command and its environment (finished
//! by crate::game_env: the file of switches' lines in it).

use super::plan::{self, Grants, Input};
use super::{Plan, path_norm};
use std::path::{Path, PathBuf};

/// The game's environment as the game will have it: the builder's, then the command's changes (crate::game_env's
/// among them). Windows' names are case-blind: kept upper-cased.
struct Env(std::collections::BTreeMap<String, String>);

impl Env {
    fn get(&self, name: &str) -> Option<&str> {
        self.0.get(&name.to_ascii_uppercase()).map(String::as_str).filter(|v| !v.is_empty())
    }

    fn of(cmd: &std::process::Command) -> Self {
        let mut env: std::collections::BTreeMap<String, String> = std::env::vars_os()
            .map(|(k, v)| (k.to_string_lossy().to_ascii_uppercase(), v.to_string_lossy().into_owned()))
            .collect();
        for (k, v) in cmd.get_envs() {
            let k = k.to_string_lossy().to_ascii_uppercase();
            match v {
                Some(v) => {
                    env.insert(k, v.to_string_lossy().into_owned());
                }
                None => {
                    env.remove(&k);
                }
            }
        }
        Self(env)
    }
}

/// `p` made whole against `cwd`, as the game's `GetFullPathNameW` would (its working folder is the command's).
fn whole(p: Option<&str>, cwd: &Path) -> Option<String> {
    let p = p.filter(|p| !p.is_empty())?;
    std::path::absolute(cwd.join(p)).ok()?.to_str().map(str::to_owned)
}

fn exists(p: &str) -> bool {
    Path::new(p).exists()
}

fn is_dir(p: Option<&str>) -> bool {
    p.is_some_and(|p| Path::new(p).is_dir())
}

/// mkdir -p of a path in the plan's form (the game would make it later; its grant needs it there).
fn make_dirs(p: &str) {
    if let Some(n) = path_norm(p) {
        let _ = std::fs::create_dir_all(n);
    }
}

/// A file the game writes in place made with `text` when it is not there, so its grant has a file to name.
fn prepare_file(path: Option<&str>, text: &str) {
    if let Some(p) = path.filter(|p| !exists(p)) {
        let _ = crate::fsx::write_atomic(Path::new(p), text.as_bytes());
    }
}

/// `<profile>\<name>` (host/longshot_profile.h `longshot_profile_path`, made whole): `None` without a profile.
fn profile_part(env: &Env, name: &str, cwd: &Path) -> Option<String> {
    let p = env.get("LONGSHOT_PROFILE")?;
    let mut n = p.len();
    while n > 1 && matches!(p.as_bytes()[n - 1], b'\\' | b'/') {
        n -= 1;
    }
    whole(Some(&format!("{}\\{name}", &p[..n])), cwd)
}

/// The game folder and the exe's own (host/hos_paths.h `hos_game_path_w`): an exe in `bin\` whose parent holds the
/// image (`image.bin`, or an organized folder's `data\image.bin`) has that parent for its game folder.
fn game_of(program: &Path) -> (Option<String>, Option<String>) {
    let Ok(exe) = std::path::absolute(program) else { return (None, None) };
    let Some(dir) = exe.parent() else { return (None, None) };
    let mut game = dir;
    if dir.file_name().is_some_and(|n| n.eq_ignore_ascii_case("bin"))
        && let Some(up) = dir.parent()
        && (up.join("image.bin").exists() || up.join("data\\image.bin").exists())
    {
        game = up;
    }
    (game.to_str().map(str::to_owned), dir.to_str().map(str::to_owned))
}

/// The program's own files: the exe and the DLLs in its folder.
fn program_files(program: &std::ffi::OsStr, dir: Option<&str>) -> Vec<String> {
    let mut out: Vec<String> =
        std::path::absolute(program).ok().and_then(|p| p.to_str().map(str::to_owned)).into_iter().collect();
    for e in dir.and_then(|d| std::fs::read_dir(d).ok()).into_iter().flatten().flatten() {
        let n = e.file_name().to_string_lossy().to_ascii_lowercase();
        if n.ends_with(".dll") && e.file_type().is_ok_and(|t| t.is_file()) {
            out.extend(e.path().to_str().map(str::to_owned));
        }
    }
    out.sort();
    out.dedup();
    out
}

/// The game's arguments as host/sandbox_windows.c `found_of` read them: `--user`, `--romfs`, the image.
#[derive(Default)]
struct Args {
    user: Option<String>,
    romfs: Option<String>,
    image: Option<String>,
    /// `--mod-tests <folder>`: the test mode's folder.
    mod_tests: Option<String>,
}

fn args_of(args: &[String]) -> Args {
    let mut a = Args::default();
    let mut it = args.iter();
    while let Some(x) = it.next() {
        match x.as_str() {
            "--romfs" => a.romfs = it.next().cloned().or(a.romfs),
            "--user" => a.user = it.next().cloned().or(a.user),
            "--compile-shaders" => {
                it.next();
            }
            "--mod-tests" => a.mod_tests = it.next().cloned().or(a.mod_tests),
            _ if x.starts_with("--") => {}
            _ if a.image.is_none() => a.image = Some(x.clone()),
            _ => {}
        }
    }
    a
}

/// The profile's saves folder made and tried (host/save_dir.h `hos_save_dir_check_from`): `None` when there is no
/// profile or it cannot be used (the game then refuses to start, and says why).
fn saves_of(env: &Env) -> Option<String> {
    let p = env.get("LONGSHOT_PROFILE")?;
    let mut n = p.len();
    while n > 1 && matches!(p.as_bytes()[n - 1], b'\\' | b'/') {
        n -= 1;
    }
    let value = format!("{}\\saves", &p[..n]);
    let b = value.as_bytes();
    let drive = b.len() >= 3 && b[0].is_ascii_alphabetic() && b[1] == b':' && matches!(b[2], b'\\' | b'/');
    if !(drive || share_root(&value) > 0) {
        return None;
    }
    for sub in ["save", "save-work", "modstore"] {
        std::fs::create_dir_all(Path::new(&value).join(sub)).ok()?;
    }
    let probe = Path::new(&value).join("save\\.longshot-write-test");
    let wrote = std::fs::write(&probe, "ok").is_ok();
    let _ = std::fs::remove_file(&probe);
    wrote.then_some(value)
}

/// The length of a share's root (`\\server\share`) at the start of `p` (host/save_dir.h `hos_save_dir_share_root`): 0
/// when it is none (a drive's path, `\\?\` or `\\.\`).
fn share_root(p: &str) -> usize {
    let b = p.as_bytes();
    let sep = |i: usize| b.get(i).is_some_and(|c| matches!(c, b'\\' | b'/'));
    if !(sep(0) && sep(1)) || (matches!(b.get(2), Some(b'?' | b'.')) && sep(3)) {
        return 0;
    }
    let mut i = 2;
    let server = i;
    while i < b.len() && !sep(i) {
        i += 1;
    }
    if i == server || i >= b.len() {
        return 0;
    }
    i += 1;
    let share = i;
    while i < b.len() && !sep(i) {
        i += 1;
    }
    if i > share { i } else { 0 }
}

/// The player's .nup the RomFS index names (host/romfs_index.c `hos_romfs_index_nup_of`: "LSRI", version 1, the
/// path's length at 0x38, the path after the 64-byte header).
fn nup_named(index: &Path) -> Option<String> {
    use std::io::Read;
    let mut f = std::fs::File::open(index).ok()?;
    let mut head = [0u8; 0x40];
    f.read_exact(&mut head).ok()?;
    let le = |o: usize| u32::from_le_bytes([head[o], head[o + 1], head[o + 2], head[o + 3]]);
    if &head[..4] != b"LSRI" || le(4) != 1 {
        return None;
    }
    let n = le(0x38) as usize;
    if n == 0 || n >= super::PATH_MAX {
        return None;
    }
    let mut path = vec![0u8; n];
    f.read_exact(&mut path).ok()?;
    if path.contains(&0) {
        return None;
    }
    String::from_utf8(path).ok()
}

/// The .nup named by the game files' index beside the image (the game folder's when started with nothing).
fn nup_of(image: Option<&str>, game: &str, cwd: &Path) -> Option<String> {
    let dir = match image {
        Some(im) => &im[..im.rfind(['\\', '/'])?],
        None => game,
    };
    let mut index = format!("{dir}\\longshot_romfs.idx");
    if !exists(&index) && image.is_none() {
        index = format!("{dir}\\data\\longshot_romfs.idx"); // (an organized folder's, #2708)
    }
    exists(&index).then(|| nup_named(Path::new(&index))).flatten().and_then(|n| whole(Some(&n), cwd))
}

/// The settings' own folder: the file's parent when that is named `settings`, else none (no folder of its own:
/// nothing granted).
fn settings_folder_of(file: &Path) -> Option<String> {
    let dir = file.parent()?;
    (dir.file_name()? == "settings").then(|| dir.to_str().map(str::to_owned)).flatten()
}

/// A plan line's value: none holds a tab or a line's end (the plan-only run's rule: a path with one is not planned).
fn clean(s: Option<String>) -> Option<String> {
    s.filter(|s| !s.contains(['\t', '\r', '\n']))
}

/// The folders never granted, nor anything above them: the player's own folders, Windows', Program Files,
/// ProgramData (host/sandbox_windows.c `never_of`), as the game's environment has them.
fn never_of(env: &Env) -> Vec<String> {
    [
        "USERPROFILE",
        "APPDATA",
        "LOCALAPPDATA",
        "SystemRoot",
        "ProgramFiles",
        "ProgramFiles(x86)",
        "ProgramData",
        "PUBLIC",
    ]
    .iter()
    .filter_map(|n| env.get(n).map(str::to_owned))
    .collect()
}

/// The plan for the game `cmd` starts, its settings file `settings` (the builder's choice, crate::channel::Start's,
/// made ready once by crate::settings_folder; `None` none): what it is given and how, the folders and files the game
/// would make at its start made first. `Err` why the game cannot be confined.
pub(crate) fn plan_for(cmd: &std::process::Command, settings: Option<&Path>) -> Result<Plan, String> {
    let builder_cwd = std::env::current_dir().unwrap_or_else(|_| PathBuf::from("."));
    let cwd = cmd.get_current_dir().map_or_else(|| builder_cwd.clone(), |d| builder_cwd.join(d));
    let (game, program_dir) = game_of(Path::new(cmd.get_program()));
    // (the program's own files: the exe and the DLLs beside it, each its own ACE (plan::Input::program_files))
    let program_files = program_files(cmd.get_program(), program_dir.as_deref());
    let game = game.unwrap_or_else(|| ".".into());
    let organized = Path::new(&game).join("data\\image.bin").exists();
    let env = Env::of(cmd);
    let args: Vec<String> = cmd.get_args().map(|a| a.to_string_lossy().into_owned()).collect();
    let mut notes = Vec::new();

    // (the folders, as the game will find them: host/sandbox_windows.c found_of)
    let a = args_of(&args);
    let beside = a.image.is_none()
        && (Path::new(&game).join("image.bin").exists() || Path::new(&game).join("data\\image.bin").exists());
    // (the user folder: the builder's choice, crate::user_folder, an older build's user\ moved in already by the
    // channel's start, crate::channel::Start::of, which says it in hello)
    let get = |k: &str| env.get(k).map(std::ffi::OsString::from);
    let os_args: Vec<std::ffi::OsString> = cmd.get_args().map(std::ffi::OsStr::to_owned).collect();
    let user = crate::user_folder::user_of(Path::new(cmd.get_program()), &os_args, &cwd, &get, false, &mut notes)
        .and_then(|u| u.to_str().map(str::to_owned));
    let romfs = match &a.romfs {
        Some(r) => whole(Some(r), &cwd),
        None if beside => Some(format!("{game}\\romfs")),
        None => None,
    };
    let image = whole(a.image.as_deref(), &cwd);

    // (the files the game writes at the top of folders it may not write, made first: the settings, the profile's
    // profile.json, the items journal; and the profile's trust.json, which it reads)
    // (settings.toml made empty: the game reads an empty one as none, and an older Longshot's file beside it into it)
    prepare_file(settings.and_then(Path::to_str), "");
    let mods_list = profile_part(&env, "profile.json", &cwd);
    let trust = profile_part(&env, "trust.json", &cwd);
    if let Some(u) = &user {
        make_dirs(u); // (the user folder first, for the journal: the game makes it at its start)
    }
    prepare_file(mods_list.as_deref(), "{\n  \"mods\": []\n}\n");
    prepare_file(trust.as_deref(), "{\n  \"mods\": []\n}\n");
    prepare_file(plan::items_file(user.as_deref()).as_deref(), "");

    let save_dir = saves_of(&env);
    if save_dir.as_deref().is_some_and(|s| share_root(s) > 0) {
        return Err(
            "the profile's saves folder is on a network share, which the AppContainer cannot reach (it has no \
                    network)"
                .into(),
        );
    }
    let local = env.get("LOCALAPPDATA").map(str::to_owned);
    let settings_dir = settings.and_then(settings_folder_of).filter(|d| is_dir(Some(d)));
    let mods_dir = profile_part(&env, "mods", &cwd).filter(|d| is_dir(Some(d)));
    let dev_list = env.get("LONGSHOT_DEV_MODS"); // (the development mods' folders, read: four at most)
    // (the test mode's folder, `--mod-tests` else HOS_MOD_TESTS, as the game reads it (mod_tests.rs start): the game
    // names its mods in LONGSHOT_DEV_MODS only once started, past this plan, so the folder that holds them is read)
    let tests = a.mod_tests.as_deref().filter(|t| !t.is_empty()).or_else(|| env.get("HOS_MOD_TESTS"));
    // (first, so the four kept hold it)
    let dev_mods = tests
        .filter(|t| *t != "0")
        .into_iter()
        .chain(dev_list.unwrap_or("").split(';'))
        .filter(|p| !p.is_empty())
        .filter_map(|p| whole(Some(p), &cwd))
        .filter(|d| is_dir(Some(d)))
        .take(4)
        .collect();
    let store = whole(env.get("LONGSHOT_MOD_STORE"), &cwd);
    let mod_store = ["blobs", "versions"]
        .iter()
        .filter_map(|s| store.as_ref().map(|d| format!("{d}\\{s}")))
        .filter(|d| is_dir(Some(d)))
        .collect();
    let shader_store = match env.get("LONGSHOT_SHADER_STORE") {
        Some("0") => None,
        Some(s) => whole(Some(s), &cwd),
        None => local.as_ref().map(|l| format!("{l}\\Longshot\\shaders")),
    };
    let shader_cache = whole(env.get(crate::files_rules::SHADER_CACHE), &cwd);
    // (the diagnostic switches' folders, and the folders of the files they name: the plan guards them as the store)
    let mut switch_dirs: Vec<String> =
        crate::files_rules::SWITCH_DIRS.iter().filter_map(|v| whole(env.get(v), &cwd)).collect();
    for v in crate::files_rules::SWITCH_FILES {
        let parent = whole(env.get(v), &cwd).and_then(|f| Some(f.rsplit_once('\\')?.0.to_owned()));
        switch_dirs.extend(parent.filter(|d| !switch_dirs.contains(d)));
    }
    let nfc_dir = match env.get("LONGSHOT_NFC_DIR") {
        Some(d) => whole(Some(d), &cwd),
        None => whole(Some(&format!("{}\\Longshot\\nfc", local.as_deref().unwrap_or("."))), &cwd),
    };
    let ngx = local.as_ref().map(|l| format!("{l}\\Longshot\\ngx"));
    let dlss = whole(env.get("RX_VK_DLSS_DIR"), &cwd);
    let record = super::record_path_in(local.as_deref());
    let game_ngx = is_dir(Some(&format!("{game}\\ngx")));
    let input = Input {
        game_dir: Some(game.clone()),
        organized,
        program_dir,
        program_files,
        user_dir: user.clone(),
        save_dir,
        // (the settings folder read alone: its file is the builder's to write, the channel's settings_write)
        settings_dir,
        mods_list: mods_list.filter(|p| exists(p)),
        mods_trust: trust.filter(|p| exists(p)),
        mods_dir,
        dev_mods,
        mod_store,
        romfs: romfs.filter(|r| is_dir(Some(r))),
        image: image.filter(|i| exists(i)),
        nup: nup_of(image_arg(&a, &cwd).as_deref(), &game, &cwd),
        local_appdata: local.clone(),
        nfc_dir,
        shader_store,
        shader_cache,
        switch_dirs,
        dlss_dirs: [ngx, dlss].into_iter().flatten().filter(|d| is_dir(Some(d))).collect(),
        game_ngx,
        never: never_of(&env),
        record_dir: record.as_ref().map(|(_, d)| d.clone()),
    };
    let (ok, mut grants) = plan::plan(&input);
    grants.recheck(&input, super::os::real_path);
    if !ok {
        return Err(
            "the game folder is not on a drive this sandbox can grant (a share, or a path Windows takes otherwise)"
                .into(),
        );
    }
    Ok(finish(&input, &grants, user, record.map(|(f, _)| f), notes))
}

/// The image named on the command line, made whole (the index beside it names the .nup).
fn image_arg(a: &Args, cwd: &Path) -> Option<String> {
    whole(a.image.as_deref(), cwd)
}

/// The plan the builder acts on: the lines for the log (what was not granted), the roots made first and served, the
/// ACLs, what the confined game must read, the .nup, TMP, the record.
fn finish(input: &Input, grants: &Grants, user: Option<String>, record: Option<String>, notes: Vec<String>) -> Plan {
    let mut plan = Plan { said: notes, ..Plan::default() };
    for (path, why) in &grants.dropped {
        plan.said.push(format!("sandbox: not granted: {path} ({why})"));
    }
    // (what the confined game must read, probed at its start: the game folder, its user folder, the RomFS, an image
    // from elsewhere; the .nup's handle is the builder's, and the builder adds the .nup itself when it cannot open it)
    let mut needs = String::new();
    plan::needs_add(&mut needs, input.game_dir.as_deref().unwrap_or(""));
    if is_dir(user.as_deref()) {
        plan::needs_add(&mut needs, user.as_deref().unwrap_or(""));
    }
    for p in [&input.romfs, &input.image].into_iter().flatten() {
        plan::needs_add(&mut needs, p);
    }
    // (the builder's roots, each folder made first: no ACL changed on them, the builder opens and serves them)
    for g in grants.live().filter(|g| g.served) {
        if g.make {
            make_dirs(&g.path);
        }
        if exists(&g.path) || g.access.is_file() {
            plan.roots.push((g.access, g.path.clone(), g.why.to_owned()));
        }
    }
    if plan.roots.is_empty() {
        plan.fail = Some("the game folder could not be found to serve".into());
    }
    plan.grants = grants.live().filter(|g| !g.served).map(|g| (g.access, g.make, g.path.clone())).collect();
    plan.nup = clean(input.nup.clone());
    plan.needs = clean(Some(needs).filter(|n| !n.is_empty()));
    plan.temp = clean(user.map(|u| format!("{u}\\temp")));
    plan.record = clean(record);
    plan
}
