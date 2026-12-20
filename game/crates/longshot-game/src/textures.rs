//! Texture packs and recipes (`gfx.textures`): [`start`] at the game side's start, over the host's RomFS and the mods'
//! layers ([`HostGame`]), [`reload`] when the packs change while the game runs, and `game.h`'s
//! `game_texture_replacement*`, which the renderer reaches through `MkwVkHost`
//! (`gpu/vk/texture_pack.h`'s rules, `vk_texture.cpp`'s override). The work is [`api::textures`]'s; an upscale
//! recipe's job is written on a thread of its own, off the game's start.

use core::ffi::{c_char, c_int, c_void};
use std::collections::HashMap;
use std::ffi::CString;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock, PoisonError};
use std::time::{Duration, Instant};

use api::disk::OsDisk;
use api::textures::{self, Decoded, Game, Served};
use content::layers::LAYERS;

/// The largest game file read whole for its textures.
const FILE_MAX: usize = 1 << 30;
/// How long an upscale job waits for the renderer's decoder, from the game side's start.
const DECODER_WAIT: Duration = Duration::from_secs(10 * 60);

/// The game's files as the game side reads them: the host's RomFS (a .nup's index or a romfs folder) and the mods'
/// layers over it.
pub struct HostGame {
    since: Instant,
}

impl HostGame {
    /// One made now (its decoder's wait counts from now).
    #[must_use]
    pub fn new() -> Self {
        Self { since: Instant::now() }
    }
}

impl Default for HostGame {
    fn default() -> Self {
        Self::new()
    }
}

fn walk(rel: &str, depth: usize, dirs: &mut usize, out: &mut Vec<(String, u64)>) {
    *dirs += 1;
    if depth > 32 || *dirs > content::textures::MAX_DIRS {
        return;
    }
    let Some(entries) = host_sys::romfs::list(rel) else { return };
    for e in entries {
        let sub = if rel.is_empty() { e.name.clone() } else { format!("{rel}/{}", e.name) };
        if e.is_dir {
            walk(&sub, depth + 1, dirs, out);
        } else if content::textures::strip_ci(&sub, ".bntx.zs").is_some_and(|s| !s.is_empty()) {
            out.push((sub, e.size));
        }
    }
}

impl Game for HostGame {
    fn texture_files(&self) -> Vec<(String, u64)> {
        let mut out = Vec::new();
        let mut dirs = 0;
        walk("", 0, &mut dirs, &mut out);
        if dirs > content::textures::MAX_DIRS {
            host_sys::log::warn(&format!(
                "texture packs: the RomFS has over {} folders: the rest are not indexed",
                content::textures::MAX_DIRS
            ));
        }
        out.sort();
        out
    }

    fn build(&self) -> String {
        host_sys::info::build_id().to_ascii_lowercase()
    }

    fn head(&self, rel: &str, want: usize) -> Option<(Vec<u8>, u64)> {
        let b = host_sys::romfs::zs_head(rel, want)?;
        Some((b, host_sys::romfs::zs_content_size(rel)))
    }

    fn served(&self, rel: &str) -> Option<Served> {
        if let Some(path) = LAYERS.file(rel) {
            let m = std::fs::metadata(&path).ok()?;
            let mtime = m.modified().ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok());
            return Some(Served {
                source: path.to_string_lossy().into_owned(),
                size: m.len(),
                mtime: mtime.map_or(0, |d| d.as_secs()),
            });
        }
        host_sys::romfs::stat(rel).map(|size| Served { source: format!("romfs:{rel}"), size, mtime: 0 })
    }

    fn read_served(&self, rel: &str) -> Option<Vec<u8>> {
        match LAYERS.file(rel) {
            Some(path) => crate::host::zs_read_file(&path, FILE_MAX),
            None => host_sys::romfs::read_zs(rel, FILE_MAX),
        }
    }

    fn decode(&self, format: u32, width: u32, height: u32, gobs: u32, data: &[u8]) -> Decoded {
        // (the renderer is loaded by the window's thread: its decoder waited for, up to DECODER_WAIT from the start)
        loop {
            match host_sys::textures::decode(format, width, height, gobs, data) {
                host_sys::textures::Decoded::Done(rgba) => return Decoded::Done(rgba),
                host_sys::textures::Decoded::NotTaken => return Decoded::NotTaken,
                host_sys::textures::Decoded::Bad => return Decoded::Bad,
                host_sys::textures::Decoded::Never => return Decoded::NoDecoder,
                host_sys::textures::Decoded::Later if self.since.elapsed() >= DECODER_WAIT => {
                    return Decoded::NoDecoder;
                }
                host_sys::textures::Decoded::Later => std::thread::sleep(Duration::from_millis(100)),
            }
        }
    }
}

/// An item icon's file, as the game's pause menu reads it: `UI/Tex/Icon/<item>.bntx.zs` (a mod's new item's is made
/// there by the content stage, `content::plan`).
fn icon_file(item: &str) -> String {
    format!("UI/Tex/Icon/{item}.bntx.zs")
}

/// How long an item's icon waits for the renderer's decoder (the images' thread, never the game's).
const ICON_DECODER_WAIT: Duration = Duration::from_secs(30);

/// A texture's level 0 (`data` its bytes) made RGBA8 by the renderer's decoder, waited for up to
/// [`ICON_DECODER_WAIT`]; `what` names it in an error ("its icon").
fn decode_waiting(t: &content::textures::Brti, data: &[u8], what: &str) -> Result<(u32, u32, Vec<u8>), String> {
    let since = Instant::now();
    loop {
        match host_sys::textures::decode(t.format, t.width, t.height, t.gobs, data) {
            host_sys::textures::Decoded::Done(rgba) => return Ok((t.width, t.height, rgba)),
            host_sys::textures::Decoded::NotTaken => {
                return Err(format!("{what}'s format {:#x} is not one the decoder takes", t.format));
            }
            host_sys::textures::Decoded::Bad => return Err(format!("{what}'s data is shorter than its size")),
            host_sys::textures::Decoded::Never => return Err("the renderer did not load: no decoder".into()),
            host_sys::textures::Decoded::Later if since.elapsed() >= ICON_DECODER_WAIT => {
                return Err("the renderer's decoder did not start in time".into());
            }
            host_sys::textures::Decoded::Later => std::thread::sleep(Duration::from_millis(100)),
        }
    }
}

/// The first plain 2D texture of a texture file `b`.
fn plain_2d(b: &[u8]) -> Option<content::textures::Brti> {
    content::textures::brtis(b, b.len() as u64)
        .unwrap_or_default()
        .into_iter()
        .find(|t| t.kind == content::textures::Kind::Plain2d)
}

/// The served file `rel`'s first plain 2D texture made RGBA8 ([`decode_waiting`]); `none` the error when the game
/// serves no such file, `what` what it is ("its icon").
fn first_picture(rel: &str, none: &str, what: &str) -> Result<(u32, u32, Vec<u8>), String> {
    let b = HostGame::new().read_served(rel).ok_or_else(|| none.to_owned())?;
    let t = plain_2d(&b).ok_or_else(|| format!("{what} file holds no picture Longshot reads"))?;
    let data = t.bytes(&b).ok_or_else(|| format!("{what} file is cut short"))?;
    decode_waiting(&t, data, what)
}

/// The largest side of a map picture decoded (the images' thread halves it to the mods' caps after): a mod's layer may
/// serve one of any size.
const MAP_PICTURE_SIDE: u32 = api::services::images::IMAGE_SIDE * 4;

/// A map picture file `b`'s first plain 2D texture, and its pixels RGBA8 if the renderer's decoder takes them now
/// (none past [`MAP_PICTURE_SIDE`], cut short, or the decoder not started: the content reader does not wait for it).
pub(crate) fn map_picture_now(b: &[u8]) -> Option<(content::textures::Brti, Option<Vec<u8>>)> {
    let t = plain_2d(b)?;
    let px =
        (t.width <= MAP_PICTURE_SIDE && t.height <= MAP_PICTURE_SIDE).then(|| t.bytes(b)).flatten().and_then(|data| {
            match host_sys::textures::decode(t.format, t.width, t.height, t.gobs, data) {
                host_sys::textures::Decoded::Done(rgba) => Some(rgba),
                _ => None,
            }
        });
    Some((t, px))
}

/// The folder of the UI layouts' archives, where the common textures are (`Common.Product.<n>.<platform>.bntx.zs`).
const LAYOUT_DIR: &str = "UI/Layout2Archive";
/// What a map icon's texture is named from (`MapIconTreasure_00`).
const MAP_ICON_STEM: &str = "MapIcon";
/// The largest side of the other common textures kept as map icons: an icon's (the map's are 128 px, a song's note
/// 107, a medallion 133), so the menus' small pictures are kept (355 textures, 6.6 MiB of data with the map's icons)
/// and their backgrounds and the world map, most of the file's 233 MiB, are not.
const ICON_SIDE: u32 = 256;

/// The map icons as `<Icon mapIcon>` names them, read from the layouts' common textures at the first ask: the BRTI
/// and data of each texture [`kept`] (copied out of the file, which is let go: it holds all the UI's common textures),
/// and those decoded so far. `Err`: why there are none, for the run.
struct MapIconSet {
    raw: HashMap<String, (content::textures::Brti, Vec<u8>)>,
    decoded: HashMap<String, (u32, u32, Vec<u8>)>,
    /// The bytes of `decoded`'s pixels.
    decoded_bytes: usize,
}

/// The largest side of a map icon decoded: the mods' UI shows no image over it, so a larger one is never decoded.
const MAP_ICON_SIDE: u32 = api::services::images::IMAGE_SIDE;
/// The most bytes of decoded map icons kept; an icon decoded past it is made again at each ask.
const MAP_ICONS_DECODED_BYTES: usize = api::services::images::IMAGES_BYTES;

impl MapIconSet {
    /// The map icon `name`, `<Icon mapIcon>`'s: a kept texture of an icon's size ([`icon_sized`]), as [`Self::texture`]
    /// gives it.
    fn icon(
        &mut self,
        name: &str,
        decode: impl FnOnce(&content::textures::Brti, &[u8]) -> Result<(u32, u32, Vec<u8>), String>,
    ) -> Result<(u32, u32, Vec<u8>), String> {
        if !self.raw.get(name).is_some_and(|(t, _)| icon_sized(t)) {
            return Err(format!("the game has no map icon of that name (a common UI texture, {ICON_SIDE} px or less)"));
        }
        self.texture(name, decode)
    }

    /// The kept texture `name` decoded by `decode` (its texture and data), a one-channel one made a white mask
    /// ([`masked`]): one image a name, whether a map icon or a UI texture asks for it. Kept while the budget allows.
    fn texture(
        &mut self,
        name: &str,
        decode: impl FnOnce(&content::textures::Brti, &[u8]) -> Result<(u32, u32, Vec<u8>), String>,
    ) -> Result<(u32, u32, Vec<u8>), String> {
        if let Some((w, h, px)) = self.decoded.get(name) {
            return Ok((*w, *h, px.clone()));
        }
        let (t, data) = self.raw.get(name).ok_or_else(|| "the game has no texture of that name".to_owned())?;
        if t.width > MAP_ICON_SIDE || t.height > MAP_ICON_SIDE {
            return Err(format!("its icon is {} x {} pixels: larger than the mods' UI shows", t.width, t.height));
        }
        let (w, h, mut px) = decode(t, data)?;
        if one_channel(t.format) {
            masked(&mut px);
        }
        if self.decoded_bytes + px.len() <= MAP_ICONS_DECODED_BYTES {
            self.decoded_bytes += px.len();
            self.decoded.insert(name.to_owned(), (w, h, px.clone()));
        }
        Ok((w, h, px))
    }
}

static MAP_ICONS: Mutex<Option<Result<MapIconSet, String>>> = Mutex::new(None);

/// The layouts' common textures' file: the highest version of `Common.Product.<n>...bntx.zs` the RomFS has.
fn layout_common_file() -> Option<String> {
    let entries = host_sys::romfs::list(LAYOUT_DIR)?;
    let names: Vec<String> = entries
        .into_iter()
        .filter(|e| !e.is_dir && content::textures::strip_ci(&e.name, ".bntx.zs").is_some())
        .map(|e| format!("{LAYOUT_DIR}/{}", e.name))
        .collect();
    crate::reader::file_of(&names, "Common").map(str::to_owned)
}

/// Whether the common texture `t` is a map icon as `<Icon mapIcon>` shows one: the map screen's (`MapIcon*`), or another
/// of an icon's size ([`ICON_SIDE`] a side at most).
fn icon_sized(t: &content::textures::Brti) -> bool {
    t.name.starts_with(MAP_ICON_STEM) || (t.width <= ICON_SIDE && t.height <= ICON_SIDE)
}

/// Whether the common texture `t` is kept for the mods' UI: a plain 2D texture that is a map icon ([`icon_sized`]) or one
/// of the UI textures a Canvas draws.
fn kept(t: &content::textures::Brti) -> bool {
    t.kind == content::textures::Kind::Plain2d
        && (icon_sized(t) || api::services::images::UI_TEXTURES.contains(&t.name.as_str()))
}

/// The map icons read once: the common textures' file read whole and decompressed, the data of those [`kept`] copied
/// out, the rest let go. Logged with its time.
fn read_map_icons() -> Result<MapIconSet, String> {
    let t0 = Instant::now();
    let rel = layout_common_file().ok_or("the game has no common layout textures (UI/Layout2Archive/Common...)")?;
    let b = HostGame::new().read_served(&rel).ok_or_else(|| format!("{rel}: it cannot be read or decompressed"))?;
    let read_ms = t0.elapsed().as_secs_f64() * 1e3;
    let mut raw = HashMap::new();
    for t in content::textures::brtis(&b, b.len() as u64).unwrap_or_default() {
        if kept(&t)
            && let Some(data) = t.bytes(&b)
        {
            let data = data.to_vec();
            raw.insert(t.name.clone(), (t, data));
        }
    }
    let kept_bytes: usize = raw.values().map(|(_, d)| d.len()).sum();
    host_sys::log::info(&format!(
        "mods: map icons: {rel} read ({} MiB, {read_ms:.0} ms), {} icons kept ({} KiB) in {:.0} ms",
        b.len() >> 20,
        raw.len(),
        kept_bytes >> 10,
        t0.elapsed().as_secs_f64() * 1e3
    ));
    Ok(MapIconSet { raw, decoded: HashMap::new(), decoded_bytes: 0 })
}

/// The game's item icons for `<Icon item>`, its map pictures for `<Image map>` and its map icons for `<Icon mapIcon>`
/// (`api::services::host::ItemIcons`): the file the game is served for the item's icon or the area's picture, its
/// first plain 2D texture's level 0 made RGBA8 by the renderer's decoder, or one of the layouts' common textures [`kept`]
/// (read once a run, [`read_map_icons`]). Only the map icons are kept (their data, and each one decoded); nothing is
/// written: the pixels go to the mods' UI snapshot, which only the renderer reads.
pub struct ItemIcons;

impl api::services::host::ItemIcons for ItemIcons {
    fn icon(&self, item: &str) -> Result<(u32, u32, Vec<u8>), String> {
        first_picture(&icon_file(item), "the game has no icon of that name", "its icon")
    }

    fn map_picture(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
        let game = HostGame::new();
        let b = content::read::map_picture_files(name)
            .iter()
            .find_map(|rel| game.read_served(rel))
            .ok_or_else(|| "the game has no map picture of that name".to_owned())?;
        let t = plain_2d(&b).ok_or_else(|| "its picture's file holds no picture Longshot reads".to_owned())?;
        if t.width > MAP_PICTURE_SIDE || t.height > MAP_PICTURE_SIDE {
            return Err(format!("its picture is {} x {} pixels: larger than Longshot reads", t.width, t.height));
        }
        let data = t.bytes(&b).ok_or_else(|| "its picture's file is cut short".to_owned())?;
        decode_waiting(&t, data, "its picture")
    }

    fn map_icon(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
        let mut icons = MAP_ICONS.lock().unwrap_or_else(PoisonError::into_inner);
        let set = match icons.get_or_insert_with(read_map_icons) {
            Ok(set) => set,
            Err(why) => return Err(why.clone()),
        };
        set.icon(name, |t, data| decode_waiting(t, data, "its icon"))
    }

    fn ui_texture(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
        let mut icons = MAP_ICONS.lock().unwrap_or_else(PoisonError::into_inner);
        let set = match icons.get_or_insert_with(read_map_icons) {
            Ok(set) => set,
            Err(why) => return Err(why.clone()),
        };
        if !set.raw.contains_key(name) {
            return Err("the game has no UI texture of that name".into());
        }
        set.texture(name, |t, data| decode_waiting(t, data, "its texture"))
    }
}

/// Whether a texture of `format` (a BNTX format: its type in the high byte) has one channel, R8 or BC4: the layouts'
/// masks, which they tint.
fn one_channel(format: u32) -> bool {
    matches!(format >> 8, 0x02 | 0x1d)
}

/// A one-channel mask as the decoder gives it (its value in red, green and blue, opaque) made white with the value its
/// alpha, so a tint colours it as the game's layouts do.
fn masked(px: &mut [u8]) {
    for p in px.as_chunks_mut::<4>().0 {
        p[3] = p[0];
        p[..3].fill(255);
    }
}

fn log(lines: Vec<(bool, String)>) {
    for (warn, line) in lines {
        if warn {
            host_sys::log::warn(&line);
        } else {
            host_sys::log::info(&line);
        }
    }
}

/// A replacement the renderer has been told of: kept for the process, so its id and its strings stay good while the
/// renderer's threads hold them, whatever the packs are by then.
struct Known {
    r: textures::Replacement,
    name: CString,
    mod_id: CString,
}

/// Every replacement told, by its id (its place here), and the ids of those on now.
#[derive(Default)]
struct Told {
    all: Vec<Known>,
    ids: HashMap<textures::Replacement, u32>,
    now: Vec<u32>,
}

impl Told {
    /// `replacements` are the ones on now: `true` when they are others than before.
    fn publish(&mut self, replacements: Vec<textures::Replacement>) -> bool {
        let c = |s: &str| CString::new(s.replace('\0', "?")).unwrap_or_default();
        let now: Vec<u32> = replacements
            .into_iter()
            .map(|r| {
                if let Some(&id) = self.ids.get(&r) {
                    return id;
                }
                let id = self.all.len() as u32;
                self.ids.insert(r.clone(), id);
                self.all.push(Known { name: c(&r.label), mod_id: c(&r.mod_id), r });
                id
            })
            .collect();
        let changed = now != self.now;
        self.now = now;
        changed
    }
}

static TOLD: OnceLock<Mutex<Told>> = OnceLock::new();
/// 0 while no pack has replaced a texture in this run; another number each time the replacements change.
static GENERATION: AtomicU64 = AtomicU64::new(0);

fn told() -> std::sync::MutexGuard<'static, Told> {
    TOLD.get_or_init(Mutex::default).lock().unwrap_or_else(PoisonError::into_inner)
}

fn publish(replacements: Vec<textures::Replacement>) {
    if told().publish(replacements) {
        GENERATION.fetch_add(1, Ordering::Release);
    }
}

/// The game's cache folder of the mods, and the packs [`reload`] was last asked for.
static CACHE_DIR: OnceLock<PathBuf> = OnceLock::new();
static ASKED: Mutex<Option<Vec<textures::Pack>>> = Mutex::new(None);
static RELOADING: Mutex<bool> = Mutex::new(false);

/// The packs and recipes worked out (`packs`: the loader's [`api::loader::Loader::texture_packs`]) and kept for the
/// renderer, before it starts; the upscale jobs not done written on a thread of their own. Once.
pub fn start(game_dir: &Path, packs: &[textures::Pack]) {
    let cache_dir = game_dir.join("modcache");
    let _ = CACHE_DIR.set(cache_dir.clone());
    let game = HostGame::new();
    let mut state = textures::start(&OsDisk, &game, &cache_dir, packs);
    log(std::mem::take(&mut state.log));
    textures::set_start_recipes(std::mem::take(&mut state.recipes));
    publish(std::mem::take(&mut state.replacements));
    let jobs = std::mem::take(&mut state.jobs);
    if jobs.is_empty() {
        return;
    }
    let spawned = std::thread::Builder::new().name("lsmod-upscale".into()).spawn(move || {
        for job in jobs {
            log(textures::write_job(&OsDisk, &game, &cache_dir, job));
        }
    });
    if spawned.is_err() {
        host_sys::log::warn("texture packs: the upscale jobs' thread could not start: their jobs are not written");
    }
}

/// The packs worked out again while the game runs, off the game's threads: the renderer takes them once they are.
/// A later call before that is done takes its place. Recipes and upscale jobs stay the start's.
pub fn reload(packs: Vec<textures::Pack>) {
    let Some(cache_dir) = CACHE_DIR.get() else { return };
    let mut reloading = RELOADING.lock().unwrap_or_else(PoisonError::into_inner);
    *ASKED.lock().unwrap_or_else(PoisonError::into_inner) = Some(packs);
    if *reloading {
        return;
    }
    let spawned = std::thread::Builder::new().name("lsmod-texpacks".into()).spawn(move || {
        loop {
            let packs = {
                // (both locks, as the caller takes them: a call between the last take and the end is not lost)
                let mut reloading = RELOADING.lock().unwrap_or_else(PoisonError::into_inner);
                let Some(packs) = ASKED.lock().unwrap_or_else(PoisonError::into_inner).take() else {
                    *reloading = false;
                    return;
                };
                packs
            };
            let mut state = textures::start(&OsDisk, &HostGame::new(), cache_dir, &packs);
            log(std::mem::take(&mut state.log));
            publish(state.replacements);
        }
    });
    if spawned.is_err() {
        host_sys::log::warn("texture packs: no thread to read them again: they apply at the next start");
    } else {
        *reloading = true;
    }
}

/// The largest side a pack's image is given at (`game_texture_replacement_image`'s `max_side` 0).
pub const GAME_TEXTURE_PACK_MAX_SIDE: u32 = 8192;
const _: () = assert!(GAME_TEXTURE_PACK_MAX_SIDE == content::textures::MAX_SIDE);

/// `game.h`'s `GameTextureReplacement`.
#[repr(C)]
pub struct GameTextureReplacement {
    /// The data's full hash.
    pub hash: u64,
    /// Its signature.
    pub signature: u64,
    /// Its size.
    pub size: u64,
    /// `<file>:<name>`.
    pub name: *const c_char,
    /// The mod.
    pub mod_id: *const c_char,
    /// The replacement's id, for [`game_texture_replacement_image`]: one for these bytes and this image.
    pub id: u32,
}

/// 0 while no pack has replaced a texture in this run, else a number that changes when the replacements do. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_texture_replacements_generation() -> u64 {
    GENERATION.load(Ordering::Acquire)
}

/// The `i`th replacement on now: 1 with it in `*out` (its strings live as long as the process), 0 past the last.
/// Any thread.
///
/// # Safety
///
/// `out` must be null or writable for one `GameTextureReplacement`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_texture_replacement(i: c_int, out: *mut GameTextureReplacement) -> c_int {
    let (Ok(i), false) = (usize::try_from(i), out.is_null()) else { return 0 };
    let told = told();
    let Some((&id, k)) = told.now.get(i).and_then(|id| Some((id, told.all.get(*id as usize)?))) else { return 0 };
    // SAFETY: the caller's contract: out is writable. The strings' bytes stay where they are for the process (a
    // CString moved with its Vec keeps them), and nothing is taken out of `all`.
    unsafe {
        out.write(GameTextureReplacement {
            hash: k.r.hash,
            signature: k.r.signature,
            size: k.r.size,
            name: k.name.as_ptr(),
            mod_id: k.mod_id.as_ptr(),
            id,
        });
    }
    1
}

/// The images handed to the renderer, by their pixels' address, until it gives them back.
static IMAGES: Mutex<Option<HashMap<usize, Vec<u8>>>> = Mutex::new(None);

/// The image of the replacement with `id` decoded to RGBA8 (`*w` x `*h`, at most `max_side` a side; 0: the most), given back with
/// `game_texture_replacement_free`; null when it cannot be read (the log says why). Any thread.
///
/// # Safety
///
/// `w` and `h` must be null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_texture_replacement_image(
    id: u32,
    max_side: u32,
    w: *mut u32,
    h: *mut u32,
) -> *mut c_void {
    let Some(r) = told().all.get(id as usize).map(|k| k.r.clone()) else { return core::ptr::null_mut() };
    if w.is_null() || h.is_null() {
        return core::ptr::null_mut();
    }
    match textures::image(&OsDisk, &r, max_side) {
        Ok(img) => {
            // SAFETY: the caller's contract: w and h are writable.
            unsafe {
                w.write(img.width);
                h.write(img.height);
            }
            let mut px = img.rgba;
            let p = px.as_mut_ptr();
            IMAGES
                .lock()
                .unwrap_or_else(PoisonError::into_inner)
                .get_or_insert_with(HashMap::new)
                .insert(p as usize, px);
            p.cast()
        }
        Err(why) => {
            host_sys::log::warn(&format!(
                "texture packs: {}: {}: {why} (the game's own texture is drawn)",
                r.mod_id,
                r.image.display()
            ));
            core::ptr::null_mut()
        }
    }
}

/// An image `game_texture_replacement_image` gave, given back. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_texture_replacement_free(pixels: *mut c_void) {
    if let Some(m) = IMAGES.lock().unwrap_or_else(PoisonError::into_inner).as_mut() {
        m.remove(&(pixels as usize));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn replacement(hash: u64, stamp: u64) -> textures::Replacement {
        textures::Replacement {
            hash,
            signature: 1,
            size: 64,
            image: PathBuf::from("/p/mods/pack/textures/a.png"),
            label: "Tex/A:A".into(),
            mod_id: "a/pack".into(),
            stamp: (10, stamp),
        }
    }

    fn texture(name: &str, width: u32, height: u32) -> content::textures::Brti {
        content::textures::Brti {
            name: name.into(),
            format: 0,
            width,
            height,
            levels: 1,
            kind: content::textures::Kind::Plain2d,
            data: 0,
            size: 0,
            gobs: 0,
        }
    }

    fn icon_set(sides: &[(&str, u32)]) -> MapIconSet {
        let raw =
            sides.iter().map(|&(name, side)| (name.to_owned(), (texture(name, side, side), Vec::new()))).collect();
        MapIconSet { raw, decoded: HashMap::new(), decoded_bytes: 0 }
    }

    #[test]
    fn the_map_icons_and_the_other_common_textures_of_an_icons_size_are_kept() {
        assert!(kept(&texture("MapIconTreasure_00", 128, 128)));
        assert!(kept(&texture("OcarinaMelodyIcon_00", 107, 107)), "a song's note");
        assert!(kept(&texture("DataFileImportantIcon_03", 133, 133)), "a medallion");
        assert!(kept(&texture("NextActionWinBg_00", 1200, 269)), "a UI texture a Canvas draws");
        assert!(!kept(&texture("MenuBgA_00", 6133, 1467)), "a menu's background");
        assert!(!kept(&texture("Wide_00", ICON_SIDE + 1, 8)) && !kept(&texture("Tall_00", 8, ICON_SIDE + 1)));
        let cube = content::textures::Brti { kind: content::textures::Kind::Cube, ..texture("Small_00", 8, 8) };
        assert!(!kept(&cube), "not a plain 2D texture");
    }

    #[test]
    fn a_map_icon_over_the_uis_side_is_refused_before_it_is_decoded() {
        let mut set = icon_set(&[("MapIconBig", MAP_ICON_SIDE + 1), ("MapIconOk", 8)]);
        let decode =
            |t: &content::textures::Brti, _: &[u8]| Ok((t.width, t.height, vec![0; (t.width * t.height * 4) as usize]));
        let never = |_: &content::textures::Brti, _: &[u8]| -> Result<_, String> { panic!("decoded") };
        assert!(set.icon("MapIconBig", never).unwrap_err().contains("larger"));
        assert!(set.decoded.is_empty() && set.decoded_bytes == 0);
        assert_eq!(set.icon("MapIconOk", decode).unwrap().0, 8);
        assert_eq!(set.decoded_bytes, 8 * 8 * 4);
        assert!(set.icon("MapIconOk", never).is_ok(), "the second ask is the kept one");
    }

    #[test]
    fn a_kept_texture_is_one_image_whoever_asks_a_mask_white_and_a_large_ui_texture_no_map_icon() {
        let mut set = icon_set(&[("QuestionIcon_00", 2), ("NextActionWinBg_00", ICON_SIDE + 1)]);
        set.raw.get_mut("QuestionIcon_00").unwrap().0.format = 0x1d01;
        let grey = |t: &content::textures::Brti, _: &[u8]| {
            Ok((t.width, t.height, vec![128; (t.width * t.height * 4) as usize]))
        };
        let icon = set.icon("QuestionIcon_00", grey).unwrap();
        assert_eq!(icon.2[..4], [255, 255, 255, 128], "a one-channel map icon: white, its grey the alpha");
        let twice = |_: &content::textures::Brti, _: &[u8]| -> Result<_, String> { panic!("decoded twice") };
        assert_eq!(set.texture("QuestionIcon_00", twice).unwrap(), icon, "a UI texture's ask after it: the image kept");
        assert!(set.icon("NextActionWinBg_00", grey).is_err(), "a UI texture past an icon's size is no map icon");
        assert!(set.texture("NextActionWinBg_00", grey).is_ok(), "but stays a UI texture");
    }

    #[test]
    fn a_one_channel_ui_texture_is_a_white_mask_its_grey_the_alpha() {
        assert!(one_channel(0x0201) && one_channel(0x1d01), "R8 and BC4");
        assert!(!one_channel(0x0b01) && !one_channel(0x1a01) && !one_channel(0x1e01), "RGBA8, BC1, BC5: their colours");
        let mut px = vec![0, 0, 0, 255, 128, 128, 128, 255, 255, 255, 255, 255];
        masked(&mut px);
        assert_eq!(px, [255, 255, 255, 0, 255, 255, 255, 128, 255, 255, 255, 255]);
    }

    #[test]
    fn the_decoded_map_icons_stay_within_their_budget() {
        let side = 1024; // 4 MiB each
        let names: Vec<String> = (0..6).map(|i| format!("MapIcon{i}")).collect();
        let mut set = icon_set(&names.iter().map(|n| (n.as_str(), side)).collect::<Vec<_>>());
        let decode =
            |t: &content::textures::Brti, _: &[u8]| Ok((t.width, t.height, vec![0; (t.width * t.height * 4) as usize]));
        for n in &names {
            assert!(set.icon(n, decode).is_ok(), "an icon past the budget is still answered");
        }
        assert!(set.decoded_bytes <= MAP_ICONS_DECODED_BYTES);
        assert_eq!(set.decoded.len(), MAP_ICONS_DECODED_BYTES / (1024 * 1024 * 4));
    }

    #[test]
    fn a_replacements_id_stays_while_the_packs_change_and_an_edited_image_gets_another() {
        let mut t = Told::default();
        assert!(!t.publish(Vec::new()), "no pack: nothing changed");
        assert!(t.publish(vec![replacement(1, 0), replacement(2, 0)]));
        assert_eq!(t.now, [0, 1]);
        assert!(!t.publish(vec![replacement(1, 0), replacement(2, 0)]), "the same again");
        assert!(t.publish(vec![replacement(2, 0)]), "a pack switched off");
        assert_eq!(t.now, [1]);
        assert!(t.publish(vec![replacement(1, 5), replacement(2, 0)]), "an image edited");
        assert_eq!(t.now, [2, 1]);
        assert_eq!(t.all.len(), 3, "the old image's entry stays for the renderer's threads");
    }
}
