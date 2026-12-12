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
    let p = env.get("LONGSHOT_MODPACK").or_else(|| env.get("LONGSHOT_PROFILE"))?;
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
    let p = env.get("LONGSHOT_MODPACK").or_else(|| env.get("LONGSHOT_PROFILE"))?;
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

/// The note beside the image (the game folder's when started with nothing) and the dump's romfs folder it names,
/// when that is the dump the game folder was built from.
fn noted_romfs(image: Option<&str>, game: &str) -> Option<(String, String)> {
    let dir = match image {
        Some(im) => Path::new(im).parent()?.to_path_buf(),
        None => crate::game_layout::data(Path::new(game)),
    };
    let note = dir.join(crate::game_layout::ROMFS_NOTE);
    let romfs = crate::game_layout::romfs_granted(Path::new(game), &note)?;
    Some((note.to_str()?.to_owned(), romfs.to_str()?.to_owned()))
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

/// The display adapters' class: one subkey per adapter (0000, 0001, ...), also one with no display of its own.
const ADAPTERS: &str = r"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}";

/// The PCI vendor ids of this PC's display adapters, from the registry (`reg`: crate::machine_registry), no driver
/// loaded: which drivers' shader cache folders are made. Empty when none says one.
fn gpu_vendors(reg: impl Fn(&str) -> (Vec<(String, String)>, Vec<String>)) -> Vec<u32> {
    let mut vendors = Vec::new();
    for a in reg(ADAPTERS).1.iter().filter(|a| !a.is_empty() && a.bytes().all(|b| b.is_ascii_digit())) {
        let (values, _) = reg(&format!(r"{ADAPTERS}\{a}"));
        let id = values.iter().find(|v| v.0.eq_ignore_ascii_case("MatchingDeviceId"));
        // (`pci\ven_10de&dev_2684...`)
        let vendor = id.and_then(|(_, id)| {
            let id = id.to_ascii_lowercase();
            let at = id.find("ven_")? + 4;
            u32::from_str_radix(id.get(at..at + 4)?, 16).ok()
        });
        if let Some(v) = vendor.filter(|v| !vendors.contains(v)) {
            vendors.push(v);
        }
    }
    vendors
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

/// The folder beside the renderer, and the file in it, that tell the Vulkan loader of Longshot's layer under Streamline
/// (gpu/vk/vk_dlssg_layer.cpp `dlssg_layer_prepare`, which writes them itself when it is not confined).
const LAYER_DIR: &str = "longshot_vk_layer";
const LAYER_FILE: &str = "VkLayer_longshot_streamline.json";

/// The manifest's text for the renderer at `dll`, as `dlssg_layer_prepare` writes it.
fn layer_manifest(dll: &str) -> String {
    let dll = dll.replace('\\', "\\\\");
    format!(
        "{{\n  \"file_format_version\": \"1.2.0\",\n  \"layer\": {{\n    \"name\": \"VK_LAYER_LONGSHOT_streamline\",\n    \
         \"type\": \"GLOBAL\",\n    \"library_path\": \"{dll}\",\n    \"api_version\": \"1.4.0\",\n    \
         \"implementation_version\": \"1\",\n    \"description\": \"Longshot: reads when NVIDIA DLSS Frame Generation's \
         presents reach the screen\"\n  }}\n}}\n"
    )
}

/// The layer's manifest written for a game folder with Streamline, before the game starts: the game folder is written
/// nowhere by the confined game, and never is (a manifest names a DLL the loader loads, so a folder the game may write
/// would let a mod name its own for a later, unconfined start). The program folder may be reached through a link, but
/// the layer folder under its resolved location must be one of its own.
/// Best effort: without it the game starts without the layer, and says so.
fn prepare_layer(program_dir: &str, resolve: impl Fn(&str, bool) -> Result<String, &'static str>) -> Option<PathBuf> {
    let program = path_norm(program_dir)?;
    let dll = format!("{program}\\longshot_vk.dll");
    let real_program = path_norm(&resolve(&program, true).ok()?)?;
    if !is_dir(Some(&real_program)) || !exists(&format!("{real_program}\\longshot_vk.dll")) {
        return None;
    }
    let dir = format!("{real_program}\\{LAYER_DIR}");
    make_dirs(&dir);
    if !is_dir(Some(&dir)) || !resolve(&dir, false).is_ok_and(|r| super::same(&r, &dir)) {
        return None;
    }
    let file = Path::new(&dir).join(LAYER_FILE);
    let text = layer_manifest(&dll);
    if std::fs::read(&file).is_ok_and(|had| had == text.as_bytes()) {
        return Some(file);
    }
    crate::fsx::write_atomic(&file, text.as_bytes()).ok().map(|()| file)
}

/// NVIDIA's models folder under `program_data`, when it is a folder of its own: any program may write beside it, so one
/// that a link (or a link above it) makes another folder is not taken, as a served root otherwise may be.
/// `resolve(path, follow)`: the real path, links refused unless `follow`.
fn nvidia_models(program_data: &str, resolve: impl Fn(&str, bool) -> Result<String, &'static str>) -> Option<String> {
    let d = super::path_norm(&format!("{program_data}\\NVIDIA\\NGX\\models"))?;
    (is_dir(Some(&d)) && resolve(&d, false).is_ok_and(|r| super::same(&r, &d))).then_some(d)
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
    // (a dump read where it is, named beside the image, before any romfs folder: host/hos_main.c)
    let noted = a.romfs.is_none().then(|| noted_romfs(image_arg(&a, &cwd).as_deref(), &game)).flatten();
    let romfs = match &a.romfs {
        Some(r) => whole(Some(r), &cwd),
        None => noted.as_ref().map(|n| n.1.clone()).or_else(|| beside.then(|| format!("{game}\\romfs"))),
    };
    let image = whole(a.image.as_deref(), &cwd);

    // (the files the game writes at the top of folders it may not write, made first: the settings, the profile's
    // profile.json, the items journal; and the profile's trust.json, which it reads)
    // (settings.toml made empty: the game reads an empty one as none, and an older Longshot's file beside it into it)
    prepare_file(settings.and_then(Path::to_str), "");
    let modpack = whole(env.get("LONGSHOT_MODPACK"), &cwd);
    let mut pack_release = None;
    if let Some(dir) = &modpack {
        make_dirs(&format!(r"{dir}\settings"));
        make_dirs(&format!(r"{dir}\modstore"));
        pack_release = profile_part(&env, "release", &cwd).filter(|d| is_dir(Some(d)));
    }
    let mods_list = profile_part(&env, "profile.json", &cwd);
    let trust = profile_part(&env, "trust.json", &cwd);
    if let Some(u) = &user {
        make_dirs(u); // (the user folder first, for the journal: the game makes it at its start)
    }
    prepare_file(mods_list.as_deref(), "{\n  \"mods\": []\n}\n");
    prepare_file(trust.as_deref(), "{\n  \"mods\": []\n}\n");
    let save_dir = saves_of(&env);
    // (the user folder's items journal, but for a profile's start of a game that keeps it with its saves: that one's
    // own is in its saves\modstore\, which the game writes, plan::profile_items; an older game reads the user
    // folder's in every run)
    let items_per_save_tree =
        crate::game_layout::has_feature(Path::new(&game), crate::game_layout::ITEMS_PER_SAVE_TREE);
    if modpack.is_none() && !(items_per_save_tree && (save_dir.is_some() || env.get("LONGSHOT_PROFILE").is_some())) {
        prepare_file(plan::items_file(user.as_deref()).as_deref(), "");
    }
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
    let portable = crate::portable::data_of(&get, Path::new(cmd.get_program()));
    let record = super::record_path_for(portable.as_deref().and_then(Path::to_str), local.as_deref());
    let game_ngx = is_dir(Some(&format!("{game}\\ngx")));
    // (from the builder's own environment, never a file of switches: a folder outside the game's is not theirs to name)
    let streamline = program_files.iter().any(|f| f.to_ascii_lowercase().ends_with("\\sl.interposer.dll"));
    let nvidia_models =
        std::env::var("ProgramData").ok().filter(|_| streamline).and_then(|d| nvidia_models(&d, super::os::real_path));
    if let Some(d) = program_dir.as_deref().filter(|_| streamline) {
        prepare_layer(d, super::os::real_path);
    }
    let (addon_places, layer_libraries, addon_notes) = addons(&env);
    notes.extend(addon_notes);
    let input = Input {
        addon_places,
        layer_libraries,
        game_dir: Some(game.clone()),
        organized,
        program_dir,
        program_files,
        user_dir: user.clone(),
        save_dir,
        items_per_save_tree,
        // (the settings folder read alone: its file is the builder's to write, the channel's settings_write)
        settings_dir,
        modpack,
        pack_release,
        mods_list: mods_list.filter(|p| exists(p)),
        mods_trust: trust.filter(|p| exists(p)),
        mods_dir,
        dev_mods,
        mod_store,
        romfs: romfs.filter(|r| is_dir(Some(r))),
        romfs_note: noted.map(|n| n.0),
        image: image.filter(|i| exists(i)),
        nup: nup_of(image_arg(&a, &cwd).as_deref(), &game, &cwd),
        local_appdata: local.clone(),
        gpu_vendors: gpu_vendors(crate::machine_registry),
        nfc_dir,
        shader_store,
        shader_cache,
        switch_dirs,
        dlss_dirs: [ngx, dlss].into_iter().flatten().filter(|d| is_dir(Some(d))).collect(),
        game_ngx,
        nvidia_models,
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

/// The Vulkan loader's registry of implicit layers, HKEY_LOCAL_MACHINE's and the user's: each value's name a manifest,
/// its data 0 when the layer is registered on.
const IMPLICIT_LAYERS: &str = r"SOFTWARE\Khronos\Vulkan\ImplicitLayers";

/// A place an add-on uses, in the plan's form: the path, what it allows, the add-on's name.
type AddonPlace = (String, super::Access, &'static str);

/// The add-ons that are on (crate::addons: the implicit Vulkan layers the registry and `VK_ADD_IMPLICIT_LAYER_PATH` name)
/// and the places each uses, in the plan's form; every layer that is on, known or not, its manifest (read by the loader
/// through the file layer: served) and its library (loaded by Windows as the container: an ACE, [`layer_library`]);
/// and the log's lines.
fn addons(env: &Env) -> (Vec<AddonPlace>, Vec<String>, Vec<String>) {
    use crate::addons::{Bases, Platform, Want};
    let get = |k: &str| env.get(k).map(std::ffi::OsString::from);
    let added: Vec<PathBuf> = env
        .get("VK_ADD_IMPLICIT_LAYER_PATH")
        .unwrap_or("")
        .split(';')
        .filter(|p| !p.is_empty())
        .map(PathBuf::from)
        .collect();
    // (the added ones first, as the loader takes them: of two layers of one name the first is the one it loads)
    let mut manifests = crate::addons::json_files(&added);
    for (name, data) in
        crate::machine_registry(IMPLICIT_LAYERS).0.into_iter().chain(crate::user_registry(IMPLICIT_LAYERS).0)
    {
        if data == "0" {
            manifests.push(PathBuf::from(name));
        }
    }
    let layers = crate::addons::layers_on_in(&manifests, &get);
    let found = crate::addons::find(Platform::Windows, &layers, &get, &Bases::windows(&get));
    let readable: Vec<String> = ["SystemRoot", "ProgramFiles", "ProgramFiles(x86)"]
        .iter()
        .filter_map(|v| env.get(v))
        .filter_map(path_norm)
        .collect();
    let mut notes = found.notes;
    let mut libraries = Vec::new();
    let mut manifests_read = Vec::new();
    for l in &layers {
        if let Some(m) = l.manifest.to_str() {
            manifests_read.push((m.to_owned(), super::Access::FileRead, "an implicit Vulkan layer's manifest"));
        }
        match l.library.as_deref().and_then(Path::to_str).map(|p| (p, layer_library(p, &readable))) {
            Some((_, Ok(Some(lib)))) => libraries.push(lib),
            Some((p, Err(why))) => notes.push(format!("sandbox: not granted: {p} ({why}): {}'s library", l.name)),
            Some((_, Ok(None))) | None => {}
        }
    }
    // (a folder VK_ADD_IMPLICIT_LAYER_PATH names is listed by the loader before it reads a manifest there: before them
    // here too, as the plan takes so many places and no more)
    for d in added.iter().filter(|d| layers.iter().any(|l| l.manifest.parent() == Some(d.as_path()))) {
        if let Some(d) = d.to_str() {
            manifests_read.insert(0, (d.to_owned(), super::Access::FileRead, "an implicit Vulkan layer's folder"));
        }
    }
    let places = found
        .grants
        .into_iter()
        .filter_map(|g| {
            let access = match g.want {
                Want::Read => super::Access::Read,
                Want::Write => super::Access::Write,
                Want::WriteFile => super::Access::FileWrite,
            };
            Some((g.path.to_str()?.to_owned(), access, g.addon))
        })
        .chain(manifests_read)
        .collect();
    (places, libraries, notes)
}

/// A layer's library that needs an ACE of its own to load in the container: in the plan's form, not under a folder
/// every AppContainer reads already (`readable`: Windows', Program Files'; `None`). A DLL that is there alone, `Err`
/// why not: a manifest may name any file, and the container is not given another of the player's by it.
fn layer_library(path: &str, readable: &[String]) -> Result<Option<String>, &'static str> {
    let p = path_norm(path).ok_or("not a drive's whole path")?;
    if readable.iter().any(|r| super::under(&p, r)) {
        return Ok(None);
    }
    let dll = Path::new(&p).extension().is_some_and(|e| e.eq_ignore_ascii_case("dll"));
    if dll && Path::new(&p).is_file() { Ok(Some(p)) } else { Err("not a DLL that is there") }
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
    for path in &grants.omitted_layers {
        plan.said.push(format!("sandbox: not granted: {path} (the grant plan is full)"));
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
    plan.optional =
        grants.live().filter(|g| !g.served && g.why == plan::LAYER_LIBRARY).map(|g| g.path.clone()).collect();
    plan.nup = clean(input.nup.clone());
    plan.needs = clean(Some(needs).filter(|n| !n.is_empty()));
    plan.temp = clean(user.map(|u| format!("{u}\\temp")));
    plan.record = clean(record);
    plan
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The layer's manifest: made whole beside the renderer, naming that renderer by the name and in the place the
    /// renderer looks for; left alone when it is the same, put right when it is not; never through a link, and none
    /// without the renderer.
    #[test]
    fn the_layer_s_manifest_names_the_renderer_alone() {
        let root = std::env::temp_dir().join(format!("l-sbx-layer-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let game = root.to_str().unwrap();
        let own = |p: &str, _: bool| Ok(p.to_owned());
        assert_eq!(prepare_layer(game, own), None, "no renderer");
        assert!(!root.join(LAYER_DIR).exists(), "and nothing made");
        std::fs::write(root.join("longshot_vk.dll"), "x").unwrap();
        assert_eq!(prepare_layer(game, |_, _| Err("a link")), None);
        assert_eq!(
            prepare_layer(game, |p, follow| if follow { Ok(p.to_owned()) } else { Ok(r"D:\elsewhere".into()) }),
            None
        );
        assert!(!root.join(LAYER_DIR).join(LAYER_FILE).exists(), "nothing written through a link");
        let file = prepare_layer(game, own).unwrap();
        let read = || std::fs::read_to_string(&file).unwrap();
        let v: serde_json::Value = serde_json::from_str(&read()).unwrap();
        let dll = format!("{}\\longshot_vk.dll", path_norm(game).unwrap());
        assert_eq!(v["layer"]["library_path"], dll.as_str());
        let renderer = include_str!("../../../../../gpu/vk/vk_dlssg_layer.cpp");
        assert!(renderer.contains(&format!("kLayerName = {};", v["layer"]["name"])), "the renderer's name for it");
        assert!(renderer.contains(LAYER_DIR) && renderer.contains(LAYER_FILE), "and its place");
        std::fs::write(&file, "{\"layer\": {\"library_path\": \"C:\\\\evil.dll\"}}").unwrap();
        assert_eq!(prepare_layer(game, own), Some(file.clone()));
        assert!(!read().contains("evil"), "another's put right");
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn the_layer_is_prepared_under_the_resolved_game_folder() {
        let root = std::env::temp_dir().join(format!("l-sbx-layer-junction-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("longshot_vk.dll"), "x").unwrap();
        let real = path_norm(root.to_str().unwrap()).unwrap();
        let junction = format!("{real}-junction");
        let resolve = |p: &str, follow: bool| match (p == junction, follow) {
            (true, true) => Ok(real.clone()),
            (_, false) => Ok(p.to_owned()),
            _ => Err("unexpected path"),
        };
        let file = prepare_layer(&junction, resolve).unwrap();
        assert_eq!(file, root.join(LAYER_DIR).join(LAYER_FILE));
        let v: serde_json::Value = serde_json::from_slice(&std::fs::read(&file).unwrap()).unwrap();
        assert_eq!(v["layer"]["library_path"], format!("{junction}\\longshot_vk.dll"));
        assert_eq!(
            prepare_layer(&junction, |p, follow| {
                if follow {
                    Ok(real.clone())
                } else if p.ends_with(LAYER_DIR) {
                    Err("a link")
                } else {
                    Ok(p.to_owned())
                }
            }),
            None,
            "a link in place of the layer folder is refused"
        );
        std::fs::remove_dir_all(&root).unwrap();
    }

    /// A folder VK_ADD_IMPLICIT_LAYER_PATH names: the loader lists it to find its manifests, so it is served to be listed
    /// (not read: FileRead on a folder), with the manifest; one with no layer that is on is not.
    #[test]
    fn the_folder_of_an_added_layer_is_listed() {
        let root = std::env::temp_dir().join(format!("l-sbx-addlayer-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        for d in ["on", "off"] {
            std::fs::create_dir_all(root.join(d)).unwrap();
        }
        let manifest = |extra: &str| {
            format!(
                r#"{{"layer":{{"name":"VK_LAYER_LONGSHOT_TEST","library_path":".\\layer.dll",{extra}
                    "disable_environment":{{"NO_LS_TEST":"1"}}}}}}"#
            )
        };
        std::fs::write(root.join("on/x.json"), manifest("")).unwrap();
        std::fs::write(root.join("off/x.json"), manifest(r#""enable_environment":{"LS_TEST_LAYER":"1"},"#)).unwrap();
        let (on, off) = (root.join("on"), root.join("off"));
        let list = format!("{};{}", on.display(), off.display());
        let env = Env([("VK_ADD_IMPLICIT_LAYER_PATH".to_owned(), list)].into());
        let (places, _, _) = addons(&env);
        let has = |p: &Path| places.iter().find(|(q, _, _)| Path::new(q) == p).map(|(_, a, _)| *a);
        assert_eq!(has(&on.join("x.json")), Some(super::super::Access::FileRead), "the manifest, read");
        assert_eq!(has(&on), Some(super::super::Access::FileRead), "its folder, listed");
        assert_eq!(has(&off), None, "no layer on there: not listed");
        // (more manifests than the plan takes places: the folder first, or the loader would find none of them)
        for k in 0..40 {
            std::fs::write(on.join(format!("m{k}.json")), manifest("").replace("LONGSHOT_TEST", &format!("T{k}")))
                .unwrap();
        }
        let (places, _, _) = addons(&env);
        let at = |p: &Path| places.iter().position(|(q, _, _)| Path::new(q) == p).unwrap();
        assert!(at(&on) < at(&on.join("m0.json")), "the folder goes before its manifests");
        std::fs::remove_dir_all(&root).unwrap();
    }

    /// A layer's library gets its ACE only as a DLL that is there: a manifest may name any file, and the container must not
    /// be given one of the player's by it. Nor one under Windows' or Program Files' folders, a share, a stream or a '..'.
    #[test]
    fn a_layer_s_library_is_a_dll_alone() {
        let root = std::env::temp_dir().join(format!("l-sbx-layerdll-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("folder.dll")).unwrap();
        for f in ["layer64.DLL", "diary.txt", "id_rsa"] {
            std::fs::write(root.join(f), "x").unwrap();
        }
        let at = |f: &str| root.join(f).to_str().unwrap().to_owned();
        let of = |p: &str| layer_library(p, &[r"C:\Program Files".to_owned()]);
        assert!(of(&at("layer64.DLL")).is_ok_and(|p| p.is_some()), "a DLL");
        for bad in
            ["diary.txt", "id_rsa", "folder.dll", "not-there.dll", "diary.txt:x.dll", r"folder.dll\..\layer64.DLL"]
        {
            assert!(of(&at(bad)).is_err(), "{bad}");
        }
        assert!(of(r"\\server\share\layer.dll").is_err(), "a share");
        assert_eq!(of(r"C:\Program Files\x\layer.dll"), Ok(None), "read by every AppContainer already");
        std::fs::remove_dir_all(&root).unwrap();
    }

    /// NVIDIA's models folder is taken as a folder of its own alone: not when it is not there, not when links are in its
    /// path (the resolver refuses them, unfollowed), not when its real path is another.
    #[test]
    fn nvidia_s_models_folder_is_a_folder_of_its_own() {
        let root = std::env::temp_dir().join(format!("l-sbx-models-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let data = root.to_str().unwrap();
        let own = |p: &str, _: bool| Ok(p.to_owned());
        assert_eq!(nvidia_models(data, own), None, "not there");
        let models = root.join("NVIDIA").join("NGX").join("models");
        std::fs::create_dir_all(&models).unwrap();
        assert_eq!(nvidia_models(data, own), super::super::path_norm(models.to_str().unwrap()));
        assert_eq!(nvidia_models(data, |p, follow| if follow { Ok(p.to_owned()) } else { Err("a link") }), None);
        assert_eq!(nvidia_models(data, |_, _| Ok(r"D:\elsewhere".into())), None);
        std::fs::remove_dir_all(&root).unwrap();
    }
}

#[cfg(test)]
mod vendor_tests {
    #[test]
    fn the_adapters_vendors() {
        let reg = |path: &str| -> (Vec<(String, String)>, Vec<String>) {
            if path == super::ADAPTERS {
                return (vec![], vec!["0000".into(), "0001".into(), "Properties".into()]);
            }
            let id = if path.ends_with("0000") { r"PCI\VEN_10DE&DEV_2204" } else { r"pci\ven_1002&dev_164e" };
            (vec![("MatchingDeviceId".into(), id.into())], vec![])
        };
        assert_eq!(super::gpu_vendors(reg), [0x10de, 0x1002]);
        assert!(super::gpu_vendors(|_: &str| (vec![], vec![])).is_empty());
    }
}
