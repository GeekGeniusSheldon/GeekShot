//! What the plan is made from, found on the PC for a game started as a command ([`plan_for`]), and the files and
//! folders the game would make at its start made first (the plan's grants name them). Ported from host/sandbox_windows.c's
//! plan-only run (the plan-only run that was and the game's start before it: host/hos_main.c `user_dir_early`,
//! `load_longshot_env`, host/options_path.c `hos_options_choose`, host/nn_fs.c `hos_save_dir_choose`), which the
//! builder no longer runs: the builder works the plan out itself, as the game would have, from the game's command, its
//! environment and its file of switches.

use super::plan::{self, Grants, Input};
use super::{Plan, path_norm};
use crate::env_line::taken_from_file;
use std::path::{Path, PathBuf};

/// The game's environment as the game will have it (`load_longshot_env` done): the builder's, the command's changes,
/// then the file of switches' lines the environment does not set. Windows' names are case-blind: kept upper-cased.
struct Env(std::collections::BTreeMap<String, String>);

impl Env {
    fn get(&self, name: &str) -> Option<&str> {
        self.0.get(&name.to_ascii_uppercase()).map(String::as_str).filter(|v| !v.is_empty())
    }

    fn of(cmd: &std::process::Command, game: &Path, organized: bool) -> Self {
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
        let mut e = Self(env);
        e.overlay(game, organized);
        e
    }

    /// The file of switches' lines (host/hos_main.c `load_longshot_env`): `HOS_ENV_FILE`'s (any name but the sandbox's
    /// own), else the profile's `longshot_env.txt`, else the game folder's (`config\` organized): the game's switches
    /// alone and no paths ([`crate::env_line::line_allowed`]). A name the environment sets is the environment's.
    fn overlay(&mut self, game: &Path, organized: bool) {
        let other = self.get("HOS_ENV_FILE").map(PathBuf::from);
        let any = other.is_some();
        let file = other.or_else(|| {
            let in_profile = self
                .get("LONGSHOT_PROFILE")
                .map(|p| Path::new(p.trim_end_matches(['\\', '/'])).join("longshot_env.txt"));
            in_profile
                .filter(|p| p.exists())
                .or_else(|| Some(game.join(if organized { "config\\longshot_env.txt" } else { "longshot_env.txt" })))
        });
        let Some(text) = file.and_then(|f| std::fs::read(f).ok()) else { return };
        let text = String::from_utf8_lossy(&text);
        let mut from_file: Vec<String> = Vec::new();
        for line in text.split('\n') {
            let s = line.strip_prefix('\u{feff}').unwrap_or(line).trim_start_matches([' ', '\t']);
            let s = s.trim_end_matches(['\n', '\r', ' ', '\t']);
            if s.is_empty() || s.starts_with('#') {
                continue;
            }
            let Some((name, value)) = s.split_once('=') else { continue };
            // (a note after the value: cut at a '#' that follows a space or a tab, and the spaces before it)
            let value = match value
                .char_indices()
                .find(|&(i, c)| c == '#' && i > 0 && matches!(value.as_bytes()[i - 1], b' ' | b'\t'))
            {
                Some((i, _)) => value[..i].trim_end_matches([' ', '\t']),
                None => value,
            };
            if !taken_from_file(name, value, any) {
                continue;
            }
            let key = name.to_ascii_uppercase();
            let ours = from_file.contains(&key);
            if !ours && self.0.contains_key(&key) {
                continue; // (the environment goes first)
            }
            if !ours {
                from_file.push(key.clone());
            }
            if value.is_empty() {
                self.0.remove(&key);
            } else {
                self.0.insert(key, value.to_owned());
            }
        }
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

/// The game's arguments as host/sandbox_windows.c `found_of` read them: `--user`, `--romfs`, the image.
#[derive(Default)]
struct Args {
    user: Option<String>,
    romfs: Option<String>,
    image: Option<String>,
}

fn args_of(args: &[String]) -> Args {
    let mut a = Args::default();
    let mut it = args.iter();
    while let Some(x) = it.next() {
        match x.as_str() {
            "--romfs" => a.romfs = it.next().cloned().or(a.romfs),
            "--user" => a.user = it.next().cloned().or(a.user),
            "--compile-shaders" | "--mod-tests" => {
                it.next();
            }
            _ if x.starts_with("--") => {}
            _ if a.image.is_none() => a.image = Some(x.clone()),
            _ => {}
        }
    }
    a
}

/// The user folder the game chooses itself when it is started with nothing beside its image.bin (host/hos_main.c
/// `user_dir_early`, `saves_dir`): `None` when the game leaves the choice to later (`--user`, an image named,
/// `--prepare-shaders`, no image.bin at the game folder's top), else `%APPDATA%\Longshot` (made), or the game folder's
/// `user\` when that is a link, holds a save's journal not finished, or `%APPDATA%` is no whole path. An older build's
/// `user\` the game would move into `%APPDATA%\Longshot` is kept where it is (a cut move the game left is finished or
/// undone first, as its start would): the builder moves no saves, and the game, confined, cannot.
fn user_early(args: &[String], game: &str, env: &Env, notes: &mut Vec<String>) -> Option<String> {
    let mut it = args.iter();
    while let Some(a) = it.next() {
        let takes = matches!(
            a.as_str(),
            "--romfs"
                | "--compile-shaders"
                | "--prepare-journal"
                | "--prepare-from"
                | "--prepare-skip"
                | "--prepare-entry-limit"
                | "--set"
                | "--settings"
        );
        if a == "--user" || a == "--prepare-shaders" {
            return None;
        }
        if takes && it.len() > 0 {
            it.next();
            continue;
        }
        let settings_arg =
            matches!(a.as_str(), "--set" | "--settings") || a.starts_with("--set=") || a.starts_with("--settings=");
        if a != "--trace" && !settings_arg {
            return None; // (an image named: the game's later choice)
        }
    }
    if !Path::new(game).join("image.bin").exists() {
        return None;
    }
    let beside = format!("{game}\\user");
    let b = Path::new(&beside);
    let reparse = std::fs::symlink_metadata(b).is_ok_and(|m| {
        use std::os::windows::fs::MetadataExt;
        m.file_attributes() & 0x400 != 0
    });
    if reparse || journal_pending(b) {
        return Some(beside);
    }
    let Some(appdata) = env.get("APPDATA").filter(|a| a.as_bytes().get(1) == Some(&b':') || a.starts_with(r"\\"))
    else {
        return Some(beside);
    };
    let dir = format!("{appdata}\\Longshot");
    let d = Path::new(&dir);
    let _ = std::fs::create_dir(d);
    if !d.exists() {
        return Some(beside);
    }
    let listed = |list: &Path| -> Vec<String> {
        std::fs::read_to_string(list)
            .map(|t| {
                t.lines()
                    .map(|l| l.trim_end_matches('\r').to_owned())
                    .filter(|l| !l.is_empty() && l != "." && l != ".." && !l.contains(['/', '\\']))
                    .collect()
            })
            .unwrap_or_default()
    };
    let gone = |p: &Path| {
        if p.is_dir() && !p.is_symlink() { std::fs::remove_dir_all(p) } else { std::fs::remove_file(p) }
    };
    let clear_moving = || {
        for e in std::fs::read_dir(d).into_iter().flatten().flatten() {
            if e.file_name().to_string_lossy().starts_with(".moving-") {
                let _ = gone(&e.path());
            }
        }
    };
    // (a move that committed, cut before the old place's entries were all deleted: the new place is the saves' place)
    let moved = d.join(".moved-names");
    if moved.exists() {
        let mut left = 0;
        for name in listed(&moved) {
            let old = b.join(&name);
            let _ = gone(&old);
            left += usize::from(old.exists() || old.is_symlink());
        }
        if left == 0 {
            let _ = std::fs::remove_file(&moved);
            let _ = std::fs::remove_dir(b);
        }
        clear_moving();
        return Some(dir);
    }
    // (a move cut before its commit: its copies out of the new place, the old place has every entry)
    let moving = d.join(".moving-names");
    if moving.exists() {
        for name in listed(&moving) {
            if b.join(&name).exists() {
                let _ = gone(&d.join(&name));
            }
        }
        let _ = std::fs::remove_file(&moving);
    }
    clear_moving();
    let entries: Vec<_> =
        std::fs::read_dir(b).into_iter().flatten().flatten().filter(|e| e.file_name() != "save-work").collect();
    if entries.is_empty() {
        let _ = std::fs::remove_dir(b);
        return Some(dir);
    }
    notes.push(format!(
        "sandbox: the saves in {beside} stay there (the game's move of them to {dir} runs only unconfined, HOS_SANDBOX=0)"
    ));
    Some(beside)
}

/// Whether a save's journal is not finished in the user folder `beside` (host/hos_main.c `save_work_pending`).
fn journal_pending(beside: &Path) -> bool {
    match std::fs::read_dir(beside.join("save-work")) {
        Ok(rd) => rd.flatten().any(|e| e.file_name().to_string_lossy().ends_with(".journal")),
        Err(e) => !matches!(e.kind(), std::io::ErrorKind::NotFound),
    }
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

/// The settings' own folder (host/longshot_profile.h `longshot_settings_folder_of`): the file's parent when that is
/// named `settings`, else none (no folder of its own: nothing granted).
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

/// The plan for the game `cmd` starts: what it is given and how, the folders and files the game would make at its
/// start made first. `Err` why the game cannot be confined.
pub(crate) fn plan_for(cmd: &std::process::Command) -> Result<Plan, String> {
    let builder_cwd = std::env::current_dir().unwrap_or_else(|_| PathBuf::from("."));
    let cwd = cmd.get_current_dir().map_or_else(|| builder_cwd.clone(), |d| builder_cwd.join(d));
    let (game, program_dir) = game_of(Path::new(cmd.get_program()));
    let game = game.unwrap_or_else(|| ".".into());
    let organized = Path::new(&game).join("data\\image.bin").exists();
    let env = Env::of(cmd, Path::new(&game), organized);
    let args: Vec<String> = cmd.get_args().map(|a| a.to_string_lossy().into_owned()).collect();
    let mut notes = Vec::new();

    // (the folders, as the game will find them: host/sandbox_windows.c found_of)
    let a = args_of(&args);
    let beside = a.image.is_none()
        && (Path::new(&game).join("image.bin").exists() || Path::new(&game).join("data\\image.bin").exists());
    let early = user_early(&args, &game, &env, &mut notes);
    let user = match &a.user {
        Some(u) => whole(Some(u), &cwd),
        None if beside => early.as_deref().map_or_else(|| Some(format!("{game}\\user")), |e| whole(Some(e), &cwd)),
        None => whole(Some("user"), &cwd),
    };
    let user_chosen = a.user.is_none() && beside;
    let romfs = match &a.romfs {
        Some(r) => whole(Some(r), &cwd),
        None if beside => Some(format!("{game}\\romfs")),
        None => None,
    };
    let image = whole(a.image.as_deref(), &cwd);

    // (the files the game writes at the top of folders it may not write, made first: the settings, the profile's
    // profile.json, the items journal; and the profile's trust.json, which it reads)
    let profile = env.get("LONGSHOT_PROFILE").map(PathBuf::from);
    let options = crate::settings_folder::choose(profile.as_deref(), Path::new(&game), organized, &cwd);
    crate::settings_folder::carry(&options, profile.is_some(), Path::new(&game), organized);
    // (settings.toml made empty: the game reads an empty one as none, and an older Longshot's file beside it into it)
    prepare_file(options.to_str(), "");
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
    let settings_dir = settings_folder_of(&options).filter(|d| is_dir(Some(d)));
    let mods_dir = profile_part(&env, "mods", &cwd).filter(|d| is_dir(Some(d)));
    let dev_list = env.get("LONGSHOT_DEV_MODS"); // (the development mods' folders, read: four at most)
    let dev_mods = dev_list
        .unwrap_or("")
        .split(';')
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
    let nfc_dir = match env.get("LONGSHOT_NFC_DIR") {
        Some(d) => whole(Some(d), &cwd),
        None => whole(Some(&format!("{}\\Longshot\\nfc", local.as_deref().unwrap_or("."))), &cwd),
    };
    let ngx = local.as_ref().map(|l| format!("{l}\\Longshot\\ngx"));
    let dlss = whole(env.get("RX_VK_DLSS_DIR"), &cwd);
    let record = super::record_path_in(local.as_deref());
    let input = Input {
        game_dir: Some(game.clone()),
        organized,
        program_dir,
        user_dir: user.clone(),
        save_dir,
        // (a profile's settings folder read alone: its file is the builder's to write, the channel's settings_write;
        // without one the game writes the game folder's file itself)
        settings_written: profile.is_none(),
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
        dlss_dirs: [ngx, dlss].into_iter().flatten().filter(|d| is_dir(Some(d))).collect(),
        never: never_of(&env),
        record_dir: record.as_ref().map(|(_, d)| d.clone()),
        extra_read: [whole(env.get("HOS_ENV_FILE"), &cwd), whole(env.get("SDL_GAMECONTROLLERCONFIG_FILE"), &cwd)]
            .into_iter()
            .flatten()
            .filter(|f| exists(f))
            .collect(),
    };
    let (ok, mut grants) = plan::plan(&input);
    grants.recheck(&input, super::os::real_path);
    if !ok {
        return Err(
            "the game folder is not on a drive this sandbox can grant (a share, or a path Windows takes otherwise)"
                .into(),
        );
    }
    Ok(finish(&input, &grants, user, user_chosen, record.map(|(f, _)| f), notes))
}

/// The image named on the command line, made whole (the index beside it names the .nup).
fn image_arg(a: &Args, cwd: &Path) -> Option<String> {
    whole(a.image.as_deref(), cwd)
}

/// The plan the builder acts on: the lines for the log (what was not granted), the roots made first and served, the
/// ACLs, what the confined game must read, the .nup, the user folder it chose, TMP, the record.
fn finish(
    input: &Input,
    grants: &Grants,
    user: Option<String>,
    user_chosen: bool,
    record: Option<String>,
    notes: Vec<String>,
) -> Plan {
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
    plan.user = clean(user.clone().filter(|_| user_chosen));
    plan.temp = clean(user.map(|u| format!("{u}\\temp")));
    plan.record = clean(record);
    plan
}
