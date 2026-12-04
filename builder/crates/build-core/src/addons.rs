//! Add-ons: other people's code that runs inside the game's process (a Vulkan layer the loader puts in, a library
//! `LD_PRELOAD` names) and opens files of its own there: its settings, its models, its caches. The sandbox's rules are
//! the game's, so without a grant of its own such an add-on is refused what it needs, and fails in its own way
//! (docs/dev/reference/sandbox.md, "Add-ons"): MAKO's frame generation without its settings or its model, lsfg-vk without
//! `Lossless.dll`, MangoHud without its log folder.
//!
//! One table ([`ADDONS`]): each add-on, how it is known to be on (a Vulkan layer whose manifest is found and whose
//! `enable_environment` holds, or a library in `LD_PRELOAD`), and the places it reads or writes, each from the add-on's own
//! source. An add-on that is not on is given nothing. A layer that is on and that the table does not know is said in the
//! log, given nothing of its own. Each place is a path under a base folder (the user's settings, data or cache folder, a
//! Steam library), or one an environment variable or the add-on's settings file names; the sandboxes check each against
//! their own rules ([`crate::sandbox_linux`]: never the home folder or above, nor a base folder itself;
//! [`crate::sandbox_windows`]: its never list) before granting it, and say what they dropped.
//!
//! The table is code, reviewed as code: no file a player or a mod can write adds to it.

use std::ffi::OsString;
use std::io::Read;
use std::path::{Path, PathBuf};

/// What an add-on does at a place.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Want {
    /// Reads it (a file, or a folder and all in it).
    Read,
    /// Writes in it: a folder, made first when it is not there.
    Write,
    /// Writes one file in place: made before confinement (a folder above it would be too wide).
    WriteFile,
}

/// A base folder, as the add-on itself finds it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Base {
    /// `$XDG_CONFIG_HOME`, else `~/.config`.
    Config,
    /// `$XDG_DATA_HOME`, else `~/.local/share`.
    Data,
    /// `$XDG_CACHE_HOME`, else `~/.cache`.
    Cache,
    /// Each Steam library's `steamapps/common` the add-ons look in ([`steam_commons`]).
    SteamCommon,
    /// Windows: `%APPDATA%`.
    AppData,
    /// Windows: `%LOCALAPPDATA%`.
    LocalAppData,
}

/// Where a place is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum At {
    /// Under a base folder.
    In(Base, &'static str),
    /// The value of an environment variable, when set: a file or a folder.
    Var(&'static str),
    /// The folder of the file an environment variable names, joined with this (empty: the folder itself).
    VarFolder(&'static str, &'static str),
    /// The value of this key in the add-on's settings files ([`Addon::settings`]): a file or a folder.
    Key(&'static str),
    /// The folder of every value in the add-on's settings files that ends so (vkBasalt's effects, `name = /x/y.fx`).
    KeyEnding(&'static str),
}

/// One place an add-on uses.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Place {
    /// Where.
    pub at: At,
    /// What it does there.
    pub want: Want,
}

/// How an add-on is known to be on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum On {
    /// A Vulkan layer of this name is on; a name ending in `*` is a prefix (`VK_LAYER_MANGOHUD_overlay_*`).
    Layer(&'static str),
    /// A library whose file name starts so is in `LD_PRELOAD`.
    Preload(&'static str),
}

/// One add-on.
#[derive(Clone, Copy, Debug)]
pub struct Addon {
    /// Its name, for the log.
    pub name: &'static str,
    /// How it is known to be on: any of these.
    pub on: &'static [On],
    /// Its settings files, read for [`At::Key`] and [`At::KeyEnding`] (each one there, 64 KiB at most).
    pub settings: &'static [At],
    /// What it uses on Linux.
    pub linux: &'static [Place],
    /// What it uses on Windows.
    pub windows: &'static [Place],
    /// A service it reaches that the sandbox closes, and cannot open for it alone (a socket, a bus, named objects): said
    /// in the log when it is on, with what to do instead. Places give it nothing there.
    pub closed: Option<&'static str>,
}

const fn read(at: At) -> Place {
    Place { at, want: Want::Read }
}
const fn write(at: At) -> Place {
    Place { at, want: Want::Write }
}
const fn write_file(at: At) -> Place {
    Place { at, want: Want::WriteFile }
}

/// The add-ons the sandbox knows. A new one is a reviewed change here, its places from its own source.
pub const ADDONS: &[Addon] = &[
    // (MAKO Renderer, the layer of the MAKO Decky plugin (github.com/eugeniosegala/MAKO, engine/): its settings
    // (mako-common configuration/config.cpp findConfigurationFile, launch.cpp), its status for the plugin
    // (mako-render runtime_status.cpp: the settings' folder's runtime-state/), MAKO FG's model and shader cache
    // (mako-common helpers/paths.cpp), its pipeline cache (mako-backend mako.cpp findCacheFilePath), its captures
    // (mako-render frame_recorder.cpp), Lossless Scaling's DLL for LS1 (paths.cpp findShaderDll, config's `dll`))
    Addon {
        name: "MAKO Renderer",
        on: &[On::Layer("VK_LAYER_MAKO_render"), On::Layer("VK_LAYER_MAKO_spatial_scaling")],
        settings: &[At::Var("MAKO_CONFIG"), At::In(Base::Config, "mako-render/conf.toml")],
        linux: &[
            read(At::In(Base::Config, "mako-render")),
            write(At::In(Base::Config, "mako-render/runtime-state")),
            read(At::Var("MAKO_CONFIG")),
            write(At::VarFolder("MAKO_CONFIG", "runtime-state")),
            read(At::Var("MAKO_LAUNCH_CONFIG")),
            read(At::In(Base::Data, "mako-render")),
            write(At::In(Base::Data, "mako-render/captures")),
            read(At::Var("MAKO_FG_PACKAGE")),
            write(At::In(Base::Cache, "mako-render")),
            write_file(At::In(Base::Cache, "mako_pipeline_cache.bin")),
            write_file(At::In(Base::Cache, "mako_pipeline_cache-32.bin")),
            read(At::Var("MAKO_VKBASALT_SHADER_DIR")),
            read(At::Var("MAKO_DLL_PATH")),
            read(At::Key("dll")),
            read(At::In(Base::SteamCommon, "Lossless Scaling")),
        ],
        windows: &[],
        closed: None,
    },
    // (lsfg-vk (git.lsfg-vk.dev/lsfg-vk-archive): lsfg-vk-common configuration/config.cpp (LSFGVK_CONFIG, conf.toml,
    // `dll`, LSFGVK_DLL_PATH), helpers/paths.cpp (Lossless.dll), lsfg-vk-backend lsfgvk.cpp (its pipeline cache). Its
    // older layer was VK_LAYER_LS_frame_generation, with lsfg-vk/conf.toml too)
    Addon {
        name: "lsfg-vk",
        on: &[On::Layer("VK_LAYER_LSFGVK_frame_generation"), On::Layer("VK_LAYER_LS_frame_generation")],
        settings: &[At::Var("LSFGVK_CONFIG"), At::Var("LSFG_CONFIG"), At::In(Base::Config, "lsfg-vk/conf.toml")],
        linux: &[
            read(At::In(Base::Config, "lsfg-vk")),
            read(At::Var("LSFGVK_CONFIG")),
            read(At::Var("LSFG_CONFIG")),
            read(At::Var("LSFGVK_DLL_PATH")),
            read(At::Key("dll")),
            read(At::In(Base::SteamCommon, "Lossless Scaling")),
            write_file(At::In(Base::Cache, "lsfg-vk_pipeline_cache.bin")),
        ],
        windows: &[],
        closed: None,
    },
    // (MangoHud (github.com/flightlessmango/MangoHud): src/config.cpp (MANGOHUD_CONFIGFILE, ~/.config/MangoHud/),
    // overlay_params.cpp (MANGOHUD_PRESETSFILE, output_folder), logging.cpp (no output_folder: the home folder, which
    // is never granted))
    Addon {
        name: "MangoHud",
        on: &[On::Layer("VK_LAYER_MANGOHUD_overlay*")],
        settings: &[At::Var("MANGOHUD_CONFIGFILE"), At::In(Base::Config, "MangoHud/MangoHud.conf")],
        linux: &[
            read(At::In(Base::Config, "MangoHud")),
            read(At::Var("MANGOHUD_CONFIGFILE")),
            read(At::Var("MANGOHUD_PRESETSFILE")),
            write(At::Key("output_folder")),
        ],
        windows: &[],
        closed: None,
    },
    // (vkBasalt (github.com/DadSchoorse/vkBasalt): src/config.cpp (VKBASALT_CONFIG_FILE, the data and config folders'
    // vkBasalt/vkBasalt.conf), effect_reshade.cpp (reshadeIncludePath, reshadeTexturePath, each effect's file),
    // logger.cpp (VKBASALT_LOG_FILE))
    Addon {
        name: "vkBasalt",
        on: &[On::Layer("VK_LAYER_VKBASALT_post_processing")],
        settings: &[
            At::Var("VKBASALT_CONFIG_FILE"),
            At::In(Base::Config, "vkBasalt/vkBasalt.conf"),
            At::In(Base::Data, "vkBasalt/vkBasalt.conf"),
        ],
        linux: &[
            read(At::In(Base::Config, "vkBasalt")),
            read(At::In(Base::Data, "vkBasalt")),
            read(At::Var("VKBASALT_CONFIG_FILE")),
            read(At::Key("reshadeIncludePath")),
            read(At::Key("reshadeTexturePath")),
            read(At::KeyEnding(".fx")),
            write(At::VarFolder("VKBASALT_LOG_FILE", "")),
        ],
        windows: &[],
        closed: None,
    },
    // (OBS's game capture for Vulkan (github.com/nowrep/obs-vkcapture, src/capture.c): it reaches OBS over an abstract
    // socket, which the sandbox's Landlock scope closes; opening it would open every abstract socket)
    Addon {
        name: "OBS game capture (obs-vkcapture)",
        on: &[On::Layer("VK_LAYER_OBS_vkcapture*")],
        settings: &[],
        linux: &[],
        windows: &[],
        closed: Some(
            "it reaches OBS over an abstract socket, which the sandbox closes: capture the window or the screen in \
             OBS instead, or start with HOS_SANDBOX=0",
        ),
    },
    // (GameMode: libgamemodeauto asks its daemon over the session bus, which the game has not; the builder registers
    // the game itself, crate::session_bus)
    Addon {
        name: "GameMode",
        on: &[On::Preload("libgamemodeauto")],
        settings: &[],
        linux: &[],
        windows: &[],
        closed: None,
    },
    // (layers that need nothing of their own: what they use the sandbox gives already)
    Addon {
        name: "Steam's overlay and shader pre-caching",
        on: &[On::Layer("VK_LAYER_VALVE_steam_overlay*"), On::Layer("VK_LAYER_VALVE_steam_fossilize*")],
        settings: &[],
        linux: &[],
        windows: &[],
        closed: None,
    },
    Addon {
        name: "a Vulkan driver's or system layer",
        on: &[
            On::Layer("VK_LAYER_MESA_device_select"),
            On::Layer("VK_LAYER_FROG_gamescope_wsi*"),
            On::Layer("VK_LAYER_NV_optimus"),
            On::Layer("VK_LAYER_NV_present"),
            On::Layer("VK_LAYER_AMD_switchable_graphics*"),
        ],
        settings: &[],
        linux: &[],
        windows: &[],
        closed: None,
    },
];

/// A Vulkan layer that is on: its name and the manifest that names it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Layer {
    /// The layer's name (`VK_LAYER_MAKO_render`).
    pub name: String,
    /// Its manifest.
    pub manifest: PathBuf,
    /// Its library, when the manifest names it by a path (whole, or relative to the manifest's folder, as the loader
    /// takes it); `None` for a bare file name, which the system's library search finds.
    pub library: Option<PathBuf>,
}

/// A manifest's `library_path` as the loader takes it: a path with a separator is whole or relative to the manifest's
/// folder (`.\\graphics-hook64.dll`); a bare name is the system's search's.
pub fn library_of(manifest: &Path, library_path: &str) -> Option<PathBuf> {
    if !library_path.contains(['/', '\\']) {
        return None;
    }
    let p = PathBuf::from(library_path);
    let whole = if p.is_absolute() || library_path.get(1..3) == Some(":\\") {
        p
    } else {
        manifest.parent()?.join(library_path)
    };
    // (put together from its parts: no `.` left, whichever separator the manifest used)
    plain(whole.components().collect())
}

/// The layers a manifest's text declares that are on in `env`, as the Vulkan loader decides it for an implicit layer:
/// on unless its `disable_environment` variable is set (a layer with none is passed over), and, when it has an `enable_environment`, only with that
/// variable at that value. A manifest that does not parse declares none.
pub fn layers_on(text: &str, manifest: &Path, env: &dyn Fn(&str) -> Option<OsString>) -> Vec<Layer> {
    let Ok(v) = serde_json::from_str::<serde_json::Value>(text) else { return Vec::new() };
    let one = v.get("layer").into_iter();
    let many = v.get("layers").and_then(serde_json::Value::as_array).into_iter().flatten();
    let set = |k: &str| env(k).is_some_and(|v| !v.is_empty());
    one.chain(many)
        .filter_map(|l| {
            let name = l.get("name")?.as_str()?;
            let obj = |k: &str| l.get(k).and_then(serde_json::Value::as_object);
            // (an implicit layer with no disable_environment, or of the other architecture, the loader passes over)
            if obj("disable_environment").is_none_or(|d| d.is_empty() || d.keys().any(|k| set(k)))
                || l.get("library_arch").and_then(serde_json::Value::as_str).is_some_and(|a| a.starts_with("32"))
            {
                return None;
            }
            if let Some(en) = obj("enable_environment").filter(|e| !e.is_empty()) {
                let holds = en
                    .iter()
                    .any(|(k, want)| env(k).is_some_and(|v| Some(v.to_string_lossy().as_ref()) == want.as_str()));
                if !holds {
                    return None;
                }
            }
            let library =
                l.get("library_path").and_then(serde_json::Value::as_str).and_then(|p| library_of(manifest, p));
            Some(Layer { name: name.to_owned(), manifest: manifest.to_path_buf(), library })
        })
        .collect()
}

// Read only regular files and stop at the limit, even if the file grows while being read.
pub(crate) fn read_limited(path: &Path) -> Option<Vec<u8>> {
    let mut options = std::fs::OpenOptions::new();
    options.read(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.custom_flags(libc::O_NONBLOCK);
    }
    let file = options.open(path).ok()?;
    if !file.metadata().ok()?.is_file() {
        return None;
    }
    let mut bytes = Vec::new();
    file.take((64 << 10) + 1).read_to_end(&mut bytes).ok()?;
    (bytes.len() <= 64 << 10).then_some(bytes)
}

/// The layers that are on among `manifests` (each a manifest file, read up to 64 KiB), each name once.
pub fn layers_on_in(manifests: &[PathBuf], env: &dyn Fn(&str) -> Option<OsString>) -> Vec<Layer> {
    let mut out: Vec<Layer> = Vec::new();
    for m in manifests.iter().take(256) {
        let Some(text) = read_limited(m) else { continue };
        for l in layers_on(&String::from_utf8_lossy(&text), m, env) {
            if !out.iter().any(|o| o.name == l.name) {
                out.push(l);
            }
        }
    }
    out
}

/// Linux: the implicit layers' manifests the Vulkan loader reads, in its order: `VK_IMPLICIT_LAYER_PATH` alone when it
/// is set, else the user's and the system's `vulkan/implicit_layer.d` folders; and `VK_ADD_IMPLICIT_LAYER_PATH`'s.
/// Each a `.json` file, or a folder's `.json` files.
pub fn linux_manifests(env: &dyn Fn(&str) -> Option<OsString>, bases: &Bases) -> Vec<PathBuf> {
    let list = |v: &str| -> Vec<PathBuf> {
        env(v).map(|l| std::env::split_paths(&l).filter(|p| p.is_absolute()).collect()).unwrap_or_default()
    };
    let mut places = list("VK_IMPLICIT_LAYER_PATH");
    if places.is_empty() {
        let sub = "vulkan/implicit_layer.d";
        places.extend(bases.config.as_ref().map(|c| c.join(sub)));
        let config_dirs = env("XDG_CONFIG_DIRS").unwrap_or_else(|| "/etc/xdg".into());
        places.extend(std::env::split_paths(&config_dirs).filter(|p| p.is_absolute()).map(|d| d.join(sub)));
        places.push(PathBuf::from("/etc").join(sub));
        places.extend(bases.data.as_ref().map(|d| d.join(sub)));
        let data_dirs = env("XDG_DATA_DIRS").unwrap_or_else(|| "/usr/local/share:/usr/share".into());
        places.extend(std::env::split_paths(&data_dirs).filter(|p| p.is_absolute()).map(|d| d.join(sub)));
    }
    places.extend(list("VK_ADD_IMPLICIT_LAYER_PATH"));
    json_files(&places)
}

/// Each place's `.json` files: a file itself, or a folder's (sorted, as the loader reads them).
pub fn json_files(places: &[PathBuf]) -> Vec<PathBuf> {
    let mut out = Vec::new();
    for p in places {
        if p.is_file() {
            out.push(p.clone());
        } else if let Ok(rd) = std::fs::read_dir(p) {
            let mut v: Vec<PathBuf> = rd
                .flatten()
                .map(|e| e.path())
                .filter(|f| f.extension().is_some_and(|x| x.eq_ignore_ascii_case("json")) && f.is_file())
                .collect();
            v.sort();
            out.extend(v);
        }
    }
    out
}

/// The base folders, as the add-ons find them.
#[derive(Clone, Debug, Default)]
#[allow(missing_docs)]
pub struct Bases {
    pub home: Option<PathBuf>,
    pub config: Option<PathBuf>,
    pub data: Option<PathBuf>,
    pub cache: Option<PathBuf>,
    pub app_data: Option<PathBuf>,
    pub local_app_data: Option<PathBuf>,
}

impl Bases {
    /// The base folders of a Linux environment: XDG's, else under `HOME`.
    pub fn linux(env: &dyn Fn(&str) -> Option<OsString>) -> Self {
        let abs = |v: &str| env(v).map(PathBuf::from).filter(|p| p.is_absolute());
        let home = abs("HOME");
        let under = |leaf: &str| home.as_ref().map(|h| h.join(leaf));
        Self {
            config: abs("XDG_CONFIG_HOME").or_else(|| under(".config")),
            data: abs("XDG_DATA_HOME").or_else(|| under(".local/share")),
            cache: abs("XDG_CACHE_HOME").or_else(|| under(".cache")),
            home,
            ..Self::default()
        }
    }

    /// The base folders of a Windows environment.
    pub fn windows(env: &dyn Fn(&str) -> Option<OsString>) -> Self {
        let abs = |v: &str| env(v).map(PathBuf::from);
        Self {
            home: abs("USERPROFILE"),
            app_data: abs("APPDATA"),
            local_app_data: abs("LOCALAPPDATA"),
            ..Self::default()
        }
    }

    fn of(&self, b: Base) -> Vec<PathBuf> {
        match b {
            Base::Config => self.config.iter().cloned().collect(),
            Base::Data => self.data.iter().cloned().collect(),
            Base::Cache => self.cache.iter().cloned().collect(),
            Base::AppData => self.app_data.iter().cloned().collect(),
            Base::LocalAppData => self.local_app_data.iter().cloned().collect(),
            Base::SteamCommon => steam_commons(self),
        }
    }

    /// The base folders themselves: never granted, nor anything above them.
    pub fn all(&self) -> Vec<&Path> {
        [&self.home, &self.config, &self.data, &self.cache, &self.app_data, &self.local_app_data]
            .into_iter()
            .flatten()
            .map(PathBuf::as_path)
            .collect()
    }
}

/// The Steam libraries' `steamapps/common` folders the add-ons look in, as lsfg-vk's and MAKO's `findShaderDll` do:
/// the data folder's Steam, then the home folder's usual places.
pub fn steam_commons(b: &Bases) -> Vec<PathBuf> {
    let mut out: Vec<PathBuf> = b.data.iter().map(|d| d.join("Steam/steamapps/common")).collect();
    if let Some(h) = &b.home {
        for frag in [
            ".local/share/Steam/steamapps/common",
            ".steam/steam/steamapps/common",
            ".steam/debian-installation/steamapps/common",
            ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common",
            "snap/steam/common/.local/share/Steam/steamapps/common",
        ] {
            let p = h.join(frag);
            if !out.contains(&p) {
                out.push(p);
            }
        }
    }
    out
}

/// One grant an add-on asks.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Grant {
    /// The path: a file or a folder, there (or a folder to make, for [`Want::Write`]).
    pub path: PathBuf,
    /// What it allows.
    pub want: Want,
    /// The add-on's name.
    pub addon: &'static str,
}

/// What the add-ons that are on ask, and what the log says of them.
#[derive(Clone, Debug, Default)]
pub struct Found {
    /// The grants, each path once (its widest want first): the sandbox checks each against its own rules.
    pub grants: Vec<Grant>,
    /// The log's lines: each add-on on, each layer on that no add-on is, each note.
    pub notes: Vec<String>,
}

/// The platform the places are for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Platform {
    /// [`Addon::linux`].
    Linux,
    /// [`Addon::windows`].
    Windows,
}

fn matches(pattern: &str, name: &str) -> bool {
    match pattern.strip_suffix('*') {
        Some(prefix) => name.starts_with(prefix),
        None => name == pattern,
    }
}

/// Whether a library whose file name starts with `lib` is in `LD_PRELOAD` (its entries split at `:` and spaces).
fn preloaded(preload: Option<&OsString>, lib: &str) -> bool {
    preload.is_some_and(|p| {
        p.to_string_lossy()
            .split([':', ' '])
            .filter_map(|e| Path::new(e).file_name())
            .any(|f| f.to_string_lossy().starts_with(lib))
    })
}

/// A settings file's `key = value` lines (a TOML's or an INI's or MangoHud's): each value, its quotes taken off, `#` and
/// `;` lines skipped.
pub fn settings_values(text: &str) -> Vec<(String, String)> {
    settings_values_format(text, true)
}

fn settings_values_format(text: &str, toml: bool) -> Vec<(String, String)> {
    text.lines()
        .filter_map(|line| {
            let line = line.trim();
            if line.starts_with(['#', ';', '[']) {
                return None;
            }
            let (k, v) = line.split_once('=')?;
            let v = v.trim();
            let value = if toml && v.starts_with(['"', '\'']) {
                // TOML's string parser handles escapes and comments after the closing quote.
                let parsed = format!("value = {v}").parse::<toml::Table>().ok()?;
                parsed.get("value")?.as_str()?.to_owned()
            } else if !toml && v.starts_with(['"', '\'']) {
                let quote = v.chars().next()?;
                let end = v[1..].find(quote)? + 1;
                v[1..end].to_owned()
            } else {
                v.split(['#', ';']).next()?.trim().to_owned()
            };
            Some((k.trim().to_owned(), value))
        })
        .collect()
}

/// A path an add-on's place names: whole (a relative one is not the add-on's, as it reads it from another working
/// folder), with no `..` part.
fn plain(p: PathBuf) -> Option<PathBuf> {
    (p.is_absolute() && !p.components().any(|c| matches!(c, std::path::Component::ParentDir))).then_some(p)
}

/// What the add-ons that are on (`layers` on, `env` the game's environment) ask on `platform`, under `bases`.
pub fn find(platform: Platform, layers: &[Layer], env: &dyn Fn(&str) -> Option<OsString>, bases: &Bases) -> Found {
    let mut found = Found::default();
    let preload = env("LD_PRELOAD");
    let mut known = vec![false; layers.len()];
    for a in ADDONS {
        let mut on = false;
        for o in a.on {
            match o {
                On::Layer(p) => {
                    for (k, l) in layers.iter().enumerate() {
                        if matches(p, &l.name) {
                            known[k] = true;
                            on = true;
                        }
                    }
                }
                On::Preload(lib) => on |= platform == Platform::Linux && preloaded(preload.as_ref(), lib),
            }
        }
        if !on {
            continue;
        }
        let places = if platform == Platform::Linux { a.linux } else { a.windows };
        let before = found.grants.len();
        add_places(a, places, env, bases, &mut found.grants);
        let n = found.grants.len() - before;
        found.notes.push(match (n, a.closed) {
            (_, Some(why)) => {
                format!("sandbox: add-on {} is on, and needs a service the sandbox closes: {why}", a.name)
            }
            (0, None) => format!("sandbox: add-on {} is on: it needs nothing of its own", a.name),
            _ => format!("sandbox: add-on {} is on: {n} places of its own allowed", a.name),
        });
    }
    for (l, _) in layers.iter().zip(&known).filter(|(_, k)| !**k) {
        found.notes.push(format!(
            "sandbox: Vulkan layer {} is on ({}), and the sandbox knows nothing of what it needs: it has the game's \
             access alone; if it misbehaves, compare with HOS_SANDBOX=0",
            l.name,
            l.manifest.display()
        ));
    }
    found
}

fn add_places(
    a: &Addon,
    places: &[Place],
    env: &dyn Fn(&str) -> Option<OsString>,
    bases: &Bases,
    out: &mut Vec<Grant>,
) {
    let var = |v: &str| env(v).map(PathBuf::from).and_then(plain);
    let settings: Vec<(String, String)> = a
        .settings
        .iter()
        .flat_map(|s| match *s {
            At::Var(v) => var(v).into_iter().collect::<Vec<_>>(),
            At::In(b, rel) => bases.of(b).into_iter().map(|d| d.join(rel)).collect(),
            _ => Vec::new(),
        })
        .filter_map(|f| {
            let toml = matches!(a.name, "MAKO Renderer" | "lsfg-vk");
            read_limited(&f).map(|t| (t, toml))
        })
        .flat_map(|(t, toml)| settings_values_format(&String::from_utf8_lossy(&t), toml))
        .collect();
    for p in places {
        let paths: Vec<PathBuf> = match p.at {
            At::In(b, rel) => bases.of(b).into_iter().map(|d| d.join(rel)).collect(),
            At::Var(v) => var(v).into_iter().collect(),
            At::VarFolder(v, rel) => var(v)
                .and_then(|f| f.parent().map(|d| if rel.is_empty() { d.to_path_buf() } else { d.join(rel) }))
                .into_iter()
                .collect(),
            At::Key(k) => {
                settings.iter().filter(|(sk, _)| sk == k).filter_map(|(_, v)| plain(PathBuf::from(v))).collect()
            }
            At::KeyEnding(end) => settings
                .iter()
                .filter(|(_, v)| v.ends_with(end))
                .filter_map(|(_, v)| plain(PathBuf::from(v))?.parent().map(Path::to_path_buf))
                .collect(),
        };
        for path in paths.into_iter().filter_map(plain) {
            let there = match p.want {
                Want::Read => path.exists(),
                Want::WriteFile => true,
                Want::Write => true,
            };
            if !there || out.iter().any(|g| g.path == path && (g.want == p.want || g.want == Want::Write)) {
                continue;
            }
            out.push(Grant { path, want: p.want, addon: a.name });
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    fn env_of(pairs: &[(&str, &str)]) -> impl Fn(&str) -> Option<OsString> + use<> {
        let m: BTreeMap<String, OsString> = pairs.iter().map(|(k, v)| ((*k).to_owned(), OsString::from(v))).collect();
        move |k: &str| m.get(k).cloned()
    }

    fn scratch(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("longshot-addons-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    const MAKO: &str = r#"{"file_format_version":"1.2.1","layer":{"name":"VK_LAYER_MAKO_render","library_path":"x.so",
        "enable_environment":{"ENABLE_MAKO":"1"},"disable_environment":{"DISABLE_MAKO":"1"}}}"#;

    /// A layer is on as the loader decides: its enable variable at its value, its disable variable not set.
    #[test]
    fn a_layer_is_on_as_the_loader_decides() {
        let m = Path::new("/m.json");
        assert!(layers_on(MAKO, m, &env_of(&[])).is_empty(), "no ENABLE_MAKO: off");
        assert!(layers_on(MAKO, m, &env_of(&[("ENABLE_MAKO", "0")])).is_empty(), "another value: off");
        assert_eq!(layers_on(MAKO, m, &env_of(&[("ENABLE_MAKO", "1")]))[0].name, "VK_LAYER_MAKO_render");
        assert!(layers_on(MAKO, m, &env_of(&[("ENABLE_MAKO", "1"), ("DISABLE_MAKO", "1")])).is_empty());
        let always = r#"{"layers":[{"name":"VK_LAYER_A","disable_environment":{"NO_A":"1"}},{"name":"VK_LAYER_B","disable_environment":{"NO_B":"1"}}]}"#;
        let names = |e| layers_on(always, m, &e).into_iter().map(|l| l.name).collect::<Vec<_>>();
        assert_eq!(names(env_of(&[])), ["VK_LAYER_A", "VK_LAYER_B"], "no enable_environment: on");
        assert_eq!(names(env_of(&[("NO_B", "1")])), ["VK_LAYER_A"]);
        assert!(layers_on("not json", m, &env_of(&[])).is_empty());
    }

    /// The loader passes over an implicit layer without a `disable_environment`, and one of the other architecture
    /// (`library_arch`): HKEY_CURRENT_USER holds both architectures' manifests, often of one layer's name.
    #[test]
    fn a_layer_the_loader_passes_over_is_not_on() {
        let m = Path::new("/m.json");
        let of = |text: &str| layers_on(text, m, &env_of(&[])).len();
        assert_eq!(of(r#"{"layer":{"name":"VK_LAYER_A","disable_environment":{"NO_A":"1"}}}"#), 1);
        assert_eq!(of(r#"{"layer":{"name":"VK_LAYER_A"}}"#), 0, "no disable_environment");
        assert_eq!(of(r#"{"layer":{"name":"VK_LAYER_A","disable_environment":{}}}"#), 0, "an empty one");
        let arch =
            |a: &str| format!(r#"{{"layer":{{"name":"A","library_arch":"{a}","disable_environment":{{"N":"1"}}}}}}"#);
        assert_eq!((of(&arch("64")), of(&arch("x86_64")), of(&arch("32"))), (1, 1, 0), "the game is 64-bit");
    }

    /// MAKO on: its settings, status, model, caches and Lossless Scaling's folder asked, each from its own source; off
    /// (no ENABLE_MAKO), nothing (#3085's follow-up: MAKO's frame generation in the sandbox).
    #[test]
    fn mako_on_asks_its_own_places_and_off_asks_none() {
        let home = scratch("mako");
        let h = home.to_str().unwrap();
        for d in [
            ".config/mako-render",
            ".local/share/mako-render/models/mako-fg",
            ".cache",
            ".local/share/Steam/steamapps/common/Lossless Scaling",
        ] {
            std::fs::create_dir_all(home.join(d)).unwrap();
        }
        std::fs::write(home.join(".cache/mako_pipeline_cache.bin"), b"x").unwrap();
        std::fs::write(home.join("Lossless.dll"), b"x").unwrap();
        std::fs::write(
            home.join(".config/mako-render/conf.toml"),
            format!("[global]\ndll = '{}' # scaling library\n", home.join("Lossless.dll").display()),
        )
        .unwrap();
        let env = env_of(&[("HOME", h), ("ENABLE_MAKO", "1")]);
        let bases = Bases::linux(&env);
        let manifest = home.join("VkLayer_MAKO_render.json");
        std::fs::write(&manifest, MAKO).unwrap();
        let layers = layers_on_in(std::slice::from_ref(&manifest), &env);
        let found = find(Platform::Linux, &layers, &env, &bases);
        let has = |rel: &str, want: Want| found.grants.iter().any(|g| g.path == home.join(rel) && g.want == want);
        assert!(has("Lossless.dll", Want::Read));
        assert!(has(".config/mako-render", Want::Read), "{:?}", found.grants);
        assert!(has(".config/mako-render/runtime-state", Want::Write));
        assert!(has(".local/share/mako-render", Want::Read));
        assert!(has(".cache/mako-render", Want::Write));
        assert!(has(".cache/mako_pipeline_cache.bin", Want::WriteFile));
        assert!(has(".cache/mako_pipeline_cache-32.bin", Want::WriteFile), "a missing cache can be created");
        assert!(has(".local/share/Steam/steamapps/common/Lossless Scaling", Want::Read));
        assert!(!found.grants.iter().any(|g| g.path == Path::new("/opt/ls/Lossless.dll")), "a `dll` not there: none");
        assert!(found.notes[0].contains("MAKO Renderer is on"), "{:?}", found.notes);
        let off = env_of(&[("HOME", h)]);
        assert!(find(Platform::Linux, &layers_on_in(&[manifest], &off), &off, &bases).grants.is_empty());
        let _ = std::fs::remove_dir_all(&home);
    }

    /// A layer on that no add-on is: said, given nothing; one of the known ones that need nothing: said so.
    #[test]
    fn an_unknown_layer_is_said_and_given_nothing() {
        let layers = [
            Layer { name: "VK_LAYER_SOMEONE_overlay".into(), manifest: "/x/someone.json".into(), library: None },
            Layer { name: "VK_LAYER_VALVE_steam_overlay_64".into(), manifest: "/x/steam.json".into(), library: None },
        ];
        let f = find(Platform::Linux, &layers, &env_of(&[]), &Bases::default());
        assert!(f.grants.is_empty());
        assert!(f.notes.iter().any(|n| n.contains("VK_LAYER_SOMEONE_overlay is on") && n.contains("HOS_SANDBOX=0")));
        assert!(f.notes.iter().any(|n| n.contains("Steam's overlay") && n.contains("nothing of its own")));
        assert!(!f.notes.iter().any(|n| n.contains("VK_LAYER_VALVE_steam_overlay_64 is on (")));
    }

    /// Settings files' values: quotes and comments; a relative or `..` path never asked.
    #[test]
    fn settings_values_and_paths() {
        let v = settings_values(
            "# c\n[global]\ndll = \"/a/b.dll\" # scaling library\noutput_folder=/logs\ncas = 'rel/cas.fx'\n",
        );
        assert_eq!(
            v,
            [
                ("dll".into(), "/a/b.dll".into()),
                ("output_folder".into(), "/logs".into()),
                ("cas".into(), "rel/cas.fx".into())
            ]
        );
        assert!(plain(PathBuf::from("rel/x")).is_none() && plain(PathBuf::from("/a/../b")).is_none());
        assert!(preloaded(Some(&OsString::from("/usr/lib/libgamemodeauto.so.0 /x.so")), "libgamemodeauto"));
        assert!(!preloaded(Some(&OsString::from("/usr/lib/libother.so")), "libgamemodeauto"));
    }

    /// Windows: the same (OBS's manifest names `.\\graphics-hook64.dll`), a drive-relative one or a '..' never asked.
    #[cfg(windows)]
    #[test]
    fn a_layer_s_library_on_windows() {
        let m = Path::new(r"C:\ProgramData\obs-studio-hook\obs-vulkan64.json");
        let beside = Some(PathBuf::from(r"C:\ProgramData\obs-studio-hook\graphics-hook64.dll"));
        // (as text: two paths that differ in a `.` part are equal, and the plan takes none with one)
        let text = |p: Option<PathBuf>| p.map(|p| p.into_os_string());
        assert_eq!(text(library_of(m, r".\graphics-hook64.dll")), text(beside.clone()));
        assert_eq!(text(library_of(m, "./graphics-hook64.dll")), text(beside));
        assert_eq!(library_of(m, r"D:\x\layer.dll"), Some(PathBuf::from(r"D:\x\layer.dll")));
        assert_eq!(library_of(m, "layer.dll"), None, "a bare name: the system's search");
        assert_eq!(library_of(m, r"..\x\layer.dll"), None, "a '..': never asked");
        assert_eq!(library_of(m, r"D:x\layer.dll"), None, "a drive-relative path: never asked");
        assert_eq!(library_of(m, r"\x\layer.dll"), Some(PathBuf::from(r"C:\x\layer.dll")), "the manifest's drive");
    }

    /// A layer's library as the loader finds it: beside its manifest, whole, or the system's search's.
    #[cfg(not(windows))]
    #[test]
    fn a_layer_s_library() {
        let m = Path::new("/usr/share/vulkan/implicit_layer.d/x.json");
        assert_eq!(library_of(m, "./libx.so"), Some(PathBuf::from("/usr/share/vulkan/implicit_layer.d/libx.so")));
        assert_eq!(library_of(m, "/opt/x/libx.so"), Some(PathBuf::from("/opt/x/libx.so")));
        assert_eq!(library_of(m, "libx.so"), None, "a bare name: the system's search");
        assert_eq!(library_of(m, "../x/libx.so"), None, "a '..': never asked");
    }

    /// The loader's places: VK_IMPLICIT_LAYER_PATH alone when set, VK_ADD_IMPLICIT_LAYER_PATH's added.
    #[test]
    fn the_loader_s_places() {
        let d = scratch("manifests");
        std::fs::write(d.join("b.json"), "{}").unwrap();
        std::fs::write(d.join("a.json"), "{}").unwrap();
        std::fs::write(d.join("note.txt"), "").unwrap();
        let only = env_of(&[("VK_IMPLICIT_LAYER_PATH", d.to_str().unwrap())]);
        assert_eq!(linux_manifests(&only, &Bases::default()), [d.join("a.json"), d.join("b.json")]);
        let _ = std::fs::remove_dir_all(&d);
    }
}
