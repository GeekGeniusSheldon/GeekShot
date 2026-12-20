//! A mod's own images (an Image's `src`, a Canvas's image command): a PNG of its folder, read and decoded on one thread
//! of the game side's (`lsmod-images`, made at the first image any mod shows, below the game's threads), capped by
//! image and by mod.
//!
//! Three more sources share the set and its caps: the game's icon of an item (`<Icon item>`), the game's map picture
//! of an area (`<Image map>`) and the game's map icons (`<Icon mapIcon>`), read from the game's own UI textures
//! through the host's [`ItemIcons`] on the same thread. None reaches a script: their pixels go to the renderer alone.
//! A map picture larger than an image may be is halved on that thread (each 2 x 2 pixels averaged) until it fits.
//!
//! The decoding thread only reads a job's folder and path and writes its answer under the job's lock; every state a
//! frame can see is changed on the main thread ([`ImageSet::frame`], at the frame's end), so a frame's view of an
//! image never changes. An image is one file of one mod: the nodes and draw lists naming it share it. The mod's set
//! keeps the images its tree holds now ([`ImageSet::retain`] after each batch); a frame that lists one keeps its
//! pixels (an `Arc`) for as long as it lives. With no image shown nothing here runs: no thread, no allocation.

use std::path::PathBuf;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::mpsc::{Sender, channel};
use std::sync::{Arc, Mutex, OnceLock, PoisonError};

use crate::disk::Disk;
use crate::services::host::ItemIcons;

/// `MKWVK_UI_IMAGE_*`: an image's state as a frame shows it.
pub mod image_state {
    /// Being read and decoded.
    pub const LOADING: u8 = 0;
    /// Its pixels are there.
    pub const READY: u8 = 1;
    /// It failed: its place is shown.
    pub const FAILED: u8 = 2;
}

/// One image as the renderer takes it (`MkwVkUiImage`): its pixels held for as long as the frame that lists it is.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Image {
    /// The image's, never reused in a run.
    pub id: u32,
    /// [`image_state`].
    pub state: u8,
    /// Pixels across, when ready.
    pub w: u32,
    /// Pixels down.
    pub h: u32,
    /// `w * h * 4` bytes, RGBA8, rows top first, when ready.
    pub rgba: Option<Arc<[u8]>>,
}

/// Distinct image files a mod shows at once.
pub const IMAGES: usize = 64;
/// One PNG file, at most bytes.
pub const IMAGE_FILE_BYTES: usize = 4 << 20;
/// One image's width or height, at most pixels.
pub const IMAGE_SIDE: u32 = 2048;
/// One image decoded (RGBA8), at most bytes.
pub const IMAGE_BYTES: usize = 4 << 20;
/// A mod's images decoded, all together, at most bytes.
pub const IMAGES_BYTES: usize = 16 << 20;
/// A `src`'s bytes, at most.
pub const IMAGE_PATH: usize = 256;

/// Whether `p` names a PNG file of a mod's folder as a `src` may: 1 to 256 bytes of parts split by `/`, each of a-z,
/// A-Z, 0-9, `.`, `_` and `-` and neither `.` nor `..`, ending `.png` (any case). `Err` says why not.
pub fn path_ok(p: &str) -> Result<(), String> {
    let shown: String = p.chars().take(80).collect();
    if p.is_empty() || p.len() > IMAGE_PATH {
        return Err("an image's src is a path of 1 to 256 bytes in the mod's folder".into());
    }
    let parts: Vec<&str> = p.split('/').collect();
    for (i, part) in parts.iter().enumerate() {
        if part.is_empty() && i + 1 == parts.len() && i > 0 {
            return Err(format!("\"{shown}\" names a folder, not a PNG file"));
        }
        if part.is_empty() || *part == "." || *part == ".." {
            return Err(format!(
                "\"{shown}\": an image's src is a path inside the mod's folder (\"images/icon.png\": no leading '/', no \
                 empty, \".\" or \"..\" part)"
            ));
        }
        if !part.bytes().all(|c| c.is_ascii_alphanumeric() || b"._-".contains(&c)) {
            return Err(format!("\"{shown}\": an image's src is made of a-z, A-Z, 0-9, '.', '_', '-' and '/'"));
        }
    }
    if p.len() < 5 || !p[p.len() - 4..].eq_ignore_ascii_case(".png") {
        return Err(format!("\"{shown}\": an image is a PNG file of the mod's (its name ends .png)"));
    }
    Ok(())
}

/// The game's UI textures a mod's Canvas may draw (`"uiTexture:" + name`): the pieces of its menus' frames, rules,
/// diamonds and cursors, so a mod's page can be dressed as the game's own. Only these are kept from the layouts'
/// common textures (all of them would be tens of MiB).
pub const UI_TEXTURES: &[&str] = &[
    "ChallengeIndexBg_01",
    "ChallengeSelect_00",
    "CmnBtnCursorGlow_00",
    "CmnBtnCursorLine_00",
    "LocationDecoLine_01",
    "NextActionDot_00",
    "NextActionWinBg_00",
    "NextActionWinBg_01",
    "NextActionWinBg_02",
    "NextActionWinDeco_00",
    "OptionSeparateMark_00",
    "SelectItemBaseGlow_00",
    "ValidItemBase_00",
    "ValidItemBase_01",
];

/// Whether `name` is one of [`UI_TEXTURES`]; `Err` says why not.
pub fn ui_texture_ok(name: &str) -> Result<(), String> {
    if UI_TEXTURES.contains(&name) {
        return Ok(());
    }
    let shown: String = name.chars().take(40).collect();
    Err(format!("\"{shown}\" is not one of the game's UI textures a mod draws ({})", UI_TEXTURES.join(", ")))
}

/// Whether `src` is one UI takes: a PNG of the mod's folder ([`path_ok`]), an item's icon (`item:` and its name,
/// [`item_ok`]: an Icon's `item`), a map picture (`map:` and its name, [`map_ok`]: an Image's `map`), a map icon
/// (`mapIcon:` and its name, [`map_icon_ok`]: an Icon's `mapIcon`) or a UI texture (`uiTexture:` and its name,
/// [`ui_texture_ok`]).
pub fn ui_src_ok(src: &str) -> Result<(), String> {
    if let Some(n) = src.strip_prefix(game_ui::ops::ITEM_PREFIX) {
        return item_ok(n);
    }
    if let Some(n) = src.strip_prefix(game_ui::ops::MAP_PREFIX) {
        return map_ok(n);
    }
    if let Some(n) = src.strip_prefix(game_ui::ops::MAP_ICON_PREFIX) {
        return map_icon_ok(n);
    }
    if let Some(n) = src.strip_prefix(game_ui::ops::UI_TEXTURE_PREFIX) {
        return ui_texture_ok(n);
    }
    path_ok(src)
}

/// Whether `name` is a map icon as `<Icon mapIcon>` takes it: the name of one of the UI layouts' common textures
/// (letters, digits and '_', 1 to 63 bytes: a map icon's, `MapIconTreasure_00`, or another's, `OcarinaMelodyIcon_00`),
/// then `/` and its `mapIconFrame`'s when it has one, then `?grey` when it is `grey`; `Err` says why not.
pub fn map_icon_ok(name: &str) -> Result<(), String> {
    let name = name.strip_suffix(game_ui::ops::MAP_ICON_GREY).unwrap_or(name);
    let one = |n: &str| !n.is_empty() && n.len() <= 63 && n.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_');
    let ok = match name.split_once('/') {
        Some((icon, frame)) => one(icon) && one(frame),
        None => one(name),
    };
    if !ok {
        let shown: String = name.chars().take(40).collect();
        return Err(format!(
            "\"{shown}\" is not a map icon's name (a common UI texture's: letters, digits and _, MapIconTreasure_00)"
        ));
    }
    Ok(())
}

/// Whether `name` is a map picture's name as `<Image map>` takes it (letters, digits and '_', 1 to 63 bytes: the
/// `picture` `content.read.mapFrame` gives); `Err` says why not.
pub fn map_ok(name: &str) -> Result<(), String> {
    if name.is_empty() || name.len() > 63 || !name.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_') {
        let shown: String = name.chars().take(40).collect();
        return Err(format!("\"{shown}\" is not a map picture's name (the picture read.mapFrame() gives)"));
    }
    Ok(())
}

/// Whether `name` is an item's name as `<Icon item>` takes it (an actor's of the game's: letters, digits and '_', 1 to
/// 63 bytes); `Err` says why not.
pub fn item_ok(name: &str) -> Result<(), String> {
    if name.is_empty() || name.len() > 63 || !name.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_') {
        let shown: String = name.chars().take(40).collect();
        return Err(format!(
            "\"{shown}\" is not an item's name (the game's, as items.held() and content.read name it: \"Item_Bomb\")"
        ));
    }
    Ok(())
}

/// Where an image's pixels come from.
#[derive(Debug, Clone, PartialEq, Eq)]
enum Source {
    /// A PNG of the mod's folder, by its path.
    File(String),
    /// The game's icon of an item, by the item's name.
    Item(String),
    /// The game's map picture of an area, by its name.
    Map(String),
    /// One of the game's map icons, by its name.
    MapIcon(String),
    /// One of the game's UI textures, by its name.
    UiTexture(String),
}

/// As the mod's UI names it (its `src`), so a failure's log line names it as the mod does.
impl std::fmt::Display for Source {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let (prefix, n) = match self {
            Source::File(p) => ("", p),
            Source::Item(n) => (game_ui::ops::ITEM_PREFIX, n),
            Source::Map(n) => (game_ui::ops::MAP_PREFIX, n),
            Source::MapIcon(n) => (game_ui::ops::MAP_ICON_PREFIX, n),
            Source::UiTexture(n) => (game_ui::ops::UI_TEXTURE_PREFIX, n),
        };
        write!(f, "{prefix}{n}")
    }
}

/// What a set's frame reads its images from.
pub struct Sources<'a> {
    /// The mod's folder.
    pub root: Option<&'a PathBuf>,
    /// The files.
    pub disk: &'a Arc<dyn Disk>,
    /// The game's item icons and map pictures (none: an item's icon or a map picture fails).
    pub icons: Option<&'a Arc<dyn ItemIcons>>,
}

/// The decoding thread's answer: the pixels, or why not.
type Answer = Result<(u32, u32, Vec<u8>), String>;

/// What the thread does for one image.
enum Work {
    /// A PNG of the mod's folder.
    File { root: Option<PathBuf>, path: String, disk: Arc<dyn Disk> },
    /// The game's icon of an item.
    Item { name: String, icons: Option<Arc<dyn ItemIcons>> },
    /// The game's map picture of an area.
    Map { name: String, icons: Option<Arc<dyn ItemIcons>> },
    /// One of the game's map icons.
    MapIcon { name: String, icons: Option<Arc<dyn ItemIcons>> },
    /// One of the game's UI textures.
    UiTexture { name: String, icons: Option<Arc<dyn ItemIcons>> },
}

/// A picture `w` x `h` (RGBA8, rows top first) halved: each 2 x 2 pixels averaged into one (a last odd row or column
/// left out). The values are averaged as they are stored, as the renderer's decoder gives them (an sRGB texture's
/// encoded values, as a PNG's are): no colour space is converted.
fn halve(w: u32, h: u32, px: &[u8]) -> (u32, u32, Vec<u8>) {
    let (w2, h2) = (w / 2, h / 2);
    let (row, w2u) = (w as usize * 4, w2 as usize);
    let mut out = vec![0u8; w2u * h2 as usize * 4];
    for (y, line) in out.chunks_exact_mut(w2u * 4).enumerate() {
        let (a, b) = (&px[2 * y * row..], &px[(2 * y + 1) * row..]);
        for (x, o) in line.as_chunks_mut::<4>().0.iter_mut().enumerate() {
            for (c, v) in o.iter_mut().enumerate() {
                let at = 8 * x + c;
                let sum = u16::from(a[at]) + u16::from(a[at + 4]) + u16::from(b[at]) + u16::from(b[at + 4]);
                *v = ((sum + 2) / 4) as u8;
            }
        }
    }
    (w2, h2, out)
}

/// A map icon's least alpha drawn: its pixels above it are its drawn part, the rest its margin.
const ICON_DRAWN_ALPHA: u8 = 32;

/// A box of pixels: its first and last columns and rows.
type PixelBox = (usize, usize, usize, usize);

/// The box of a picture `w` x `h`'s (RGBA8) pixels with alpha above [`ICON_DRAWN_ALPHA`] (none: it draws nothing).
fn drawn_box(w: u32, h: u32, px: &[u8]) -> Option<PixelBox> {
    let (wu, hu) = (w as usize, h as usize);
    let drawn = |x: usize, y: usize| px[(y * wu + x) * 4 + 3] > ICON_DRAWN_ALPHA;
    let rows: Vec<usize> = (0..hu).filter(|&y| (0..wu).any(|x| drawn(x, y))).collect();
    let cols: Vec<usize> = (0..wu).filter(|&x| (0..hu).any(|y| drawn(x, y))).collect();
    Some((*cols.first()?, *rows.first()?, *cols.last()?, *rows.last()?))
}

/// A map icon `w` x `h` (RGBA8) cut to its drawn part: its [`drawn_box`], with `frame`'s (another icon of its size,
/// its `mapIconFrame`) taken in, so an icon and its taken variant are cut alike and lie alike. The game's map icons
/// lie in squares of one size, each drawn to its own size inside, so the same Icon box would show them at very
/// different sizes uncut. Nothing drawn: left as it is.
fn trimmed(w: u32, h: u32, px: Vec<u8>, frame: Option<&[u8]>) -> (u32, u32, Vec<u8>) {
    let (a, b) = (drawn_box(w, h, &px), frame.and_then(|f| drawn_box(w, h, f)));
    let Some((x0, y0, x1, y1)) =
        a.into_iter().chain(b).reduce(|a, b| (a.0.min(b.0), a.1.min(b.1), a.2.max(b.2), a.3.max(b.3)))
    else {
        return (w, h, px);
    };
    let wu = w as usize;
    let out: Vec<u8> = (y0..=y1).flat_map(|y| &px[(y * wu + x0) * 4..(y * wu + x1 + 1) * 4]).copied().collect();
    #[allow(clippy::cast_possible_truncation)]
    ((x1 - x0 + 1) as u32, (y1 - y0 + 1) as u32, out)
}

/// Pixels (RGBA8) in grey: each one's colour its luma (Rec. 601, on the values as they are stored, as [`halve`]
/// takes them), its alpha kept. A map icon's `grey` (the thing not feasible yet, in a mod's list or map).
fn greyed(px: &mut [u8]) {
    for p in px.as_chunks_mut::<4>().0 {
        let luma = (299 * u32::from(p[0]) + 587 * u32::from(p[1]) + 114 * u32::from(p[2]) + 500) / 1000;
        #[allow(clippy::cast_possible_truncation)]
        let l = luma.min(255) as u8;
        (p[0], p[1], p[2]) = (l, l, l);
    }
}

/// A map picture made to fit an image's caps ([`IMAGE_SIDE`] a side, [`IMAGE_BYTES`] decoded): halved ([`halve`])
/// while it is over them; `Err` when it is no picture or cannot be made to fit.
fn map_fitted(w: u32, h: u32, px: Vec<u8>) -> Answer {
    let (mut w, mut h, mut px) = (w, h, px);
    if w == 0 || h == 0 || px.len() != (w as usize) * (h as usize) * 4 {
        return Err(format!("its picture of {w} x {h} pixels holds {} bytes: not a picture", px.len()));
    }
    while w > IMAGE_SIDE || h > IMAGE_SIDE || px.len() > IMAGE_BYTES {
        if w < 2 || h < 2 {
            return Err(format!("its picture is {w} x {h} pixels: not one the mods' UI shows"));
        }
        (w, h, px) = halve(w, h, &px);
    }
    Ok((w, h, px))
}

/// One image to decode: what the thread reads, and where it puts its answer.
struct Job {
    work: Work,
    label: String,
    answer: Mutex<Option<Answer>>,
}

impl Job {
    fn run(&self) -> Answer {
        let icon = |(w, h, px): (u32, u32, Vec<u8>)| {
            if w == 0 || h == 0 || w > IMAGE_SIDE || h > IMAGE_SIDE || px.len() != (w as usize) * (h as usize) * 4 {
                return Err(format!("its icon is {w} x {h} pixels: not one the mods' UI shows"));
            }
            Ok((w, h, px))
        };
        let (root, path, disk) = match &self.work {
            Work::Item { name, icons } => {
                let Some(icons) = icons else { return Err("this game has no reader of its item icons".into()) };
                return icon(icons.icon(name)?);
            }
            Work::MapIcon { name, icons } => {
                let Some(icons) = icons else { return Err("this game has no reader of its map icons".into()) };
                let (name, grey) =
                    name.strip_suffix(game_ui::ops::MAP_ICON_GREY).map_or((name.as_str(), false), |n| (n, true));
                let (name, frame) = name.split_once('/').map_or((name, None), |(n, f)| (n, Some(f)));
                let (w, h, px) = icon(icons.map_icon(name)?)?;
                let frame = match frame {
                    Some(f) => match icons.map_icon(f).map_err(|e| format!("its frame {f}: {e}"))? {
                        (fw, fh, fpx) if (fw, fh) == (w, h) && fpx.len() == px.len() => Some(fpx),
                        (fw, fh, _) => {
                            return Err(format!("its frame {f} is {fw} x {fh} pixels, not {w} x {h} as it is"));
                        }
                    },
                    None => None,
                };
                let (w, h, mut px) = trimmed(w, h, px, frame.as_deref());
                if grey {
                    greyed(&mut px);
                }
                return Ok((w, h, px));
            }
            Work::UiTexture { name, icons } => {
                let Some(icons) = icons else { return Err("this game has no reader of its UI textures".into()) };
                return icon(icons.ui_texture(name)?);
            }
            Work::Map { name, icons } => {
                let Some(icons) = icons else { return Err("this game has no reader of its map pictures".into()) };
                let (w, h, px) = icons.map_picture(name)?;
                return map_fitted(w, h, px);
            }
            Work::File { root, path, disk } => (root, path, disk),
        };
        let Some(root) = root else { return Err("the mod has no folder to read it from".into()) };
        let bytes = disk.read_inside(root, path, IMAGE_FILE_BYTES).map_err(|e| e.to_string())?;
        let img = content::assets::png::decode_rgba(&bytes, IMAGE_SIDE).map_err(|e| e.to_string())?;
        if (img.width as usize) * (img.height as usize) * 4 > IMAGE_BYTES {
            return Err(format!(
                "it is {} x {} pixels: an image may be at most {IMAGE_BYTES} bytes decoded (1024 x 1024, 2048 x 512)",
                img.width, img.height
            ));
        }
        Ok((img.width, img.height, img.rgba))
    }
}

/// The one decoding thread, made at the first job; `None` when it could not be made.
static DECODER: OnceLock<Option<Mutex<Sender<Arc<Job>>>>> = OnceLock::new();
/// Images made in this run: an image's id is never used again.
static NEXT_ID: AtomicU32 = AtomicU32::new(0);

static INLINE: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// A fake game's images decoded on the main thread, in the frame each is made (`mod test`): what a test sees
/// at a frame's end is then never the decoding thread's luck. The game's never are.
pub fn set_inline(on: bool) {
    INLINE.store(on, std::sync::atomic::Ordering::Relaxed);
}

fn inline() -> bool {
    INLINE.load(std::sync::atomic::Ordering::Relaxed)
}

fn decoder() -> Option<&'static Mutex<Sender<Arc<Job>>>> {
    DECODER
        .get_or_init(|| {
            let (tx, rx) = channel::<Arc<Job>>();
            let made = std::thread::Builder::new().name("lsmod-images".into()).stack_size(256 << 10).spawn(move || {
                host_sys::run::thread_background(); // (the together step's binding of hos_thread_background)
                while let Ok(job) = rx.recv() {
                    let a = job.run();
                    *job.answer.lock().unwrap_or_else(PoisonError::into_inner) = Some(a);
                }
            });
            made.ok().map(|_| Mutex::new(tx))
        })
        .as_ref()
}

#[derive(Debug, Clone)]
enum State {
    /// Made in this frame: queued at its end.
    New,
    /// The thread has it.
    Queued(Arc<JobRef>),
    /// Its pixels, counted in the mod's bytes.
    Ready { w: u32, h: u32, rgba: Arc<[u8]> },
    /// It failed: its place is shown.
    Failed,
}

/// A job as the set keeps it (opaque to `Debug`).
struct JobRef(Arc<Job>);

impl std::fmt::Debug for JobRef {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0.label)
    }
}

/// One image of a mod's.
#[derive(Debug, Clone)]
struct Entry {
    id: u32,
    source: Source,
    state: State,
    why: String,
    told: bool,
}

/// A mod's images: the ones its tree holds, and the bytes of those decoded.
#[derive(Debug, Default)]
pub struct ImageSet {
    entries: Vec<Entry>,
    bytes: usize,
}

impl ImageSet {
    /// The mod's image of `src`, made (its decoding queued at the frame's end) when it has none: its id. A `src` is
    /// a path of the mod's folder, an item's icon, a map picture or a map icon. `Err`: a src [`ui_src_ok`] refuses, or a new
    /// image past [`IMAGES`].
    pub fn get(&mut self, src: &str) -> Result<u32, String> {
        if let Some(n) = src.strip_prefix(game_ui::ops::ITEM_PREFIX) {
            return self.item(n);
        }
        if let Some(n) = src.strip_prefix(game_ui::ops::MAP_PREFIX) {
            return self.map(n);
        }
        if let Some(n) = src.strip_prefix(game_ui::ops::MAP_ICON_PREFIX) {
            map_icon_ok(n)?;
            return self.of(Source::MapIcon(n.to_owned()));
        }
        if let Some(n) = src.strip_prefix(game_ui::ops::UI_TEXTURE_PREFIX) {
            ui_texture_ok(n)?;
            return self.of(Source::UiTexture(n.to_owned()));
        }
        path_ok(src)?;
        self.of(Source::File(src.to_owned()))
    }

    /// The game's icon of the item `name` (`<Icon item>`): its id, as [`ImageSet::get`]'s.
    pub fn item(&mut self, name: &str) -> Result<u32, String> {
        item_ok(name)?;
        self.of(Source::Item(name.to_owned()))
    }

    /// The game's map picture `name` (`<Image map>`): its id, as [`ImageSet::get`]'s.
    pub fn map(&mut self, name: &str) -> Result<u32, String> {
        map_ok(name)?;
        self.of(Source::Map(name.to_owned()))
    }

    fn of(&mut self, source: Source) -> Result<u32, String> {
        if let Some(e) = self.entries.iter().find(|e| e.source == source) {
            return Ok(e.id);
        }
        if self.entries.len() >= IMAGES {
            let shown: String = source.to_string().chars().take(80).collect();
            return Err(format!("a mod may show {IMAGES} images at once (\"{shown}\" would be one more)"));
        }
        // (wrapping: ids are never given back, and every mod's batches count; 0 is no image's)
        let id = NEXT_ID.fetch_add(1, Ordering::Relaxed).wrapping_add(1).max(1);
        self.entries.push(Entry { id, source, state: State::New, why: String::new(), told: false });
        Ok(id)
    }

    /// Only the images in `used` kept (the tree's after a batch): the others let go (a frame may still hold their
    /// pixels).
    pub fn retain(&mut self, used: &std::collections::BTreeSet<u32>) {
        let mut freed = 0;
        self.entries.retain(|e| {
            let keep = used.contains(&e.id);
            if !keep && let State::Ready { rgba, .. } = &e.state {
                freed += rgba.len();
            }
            keep
        });
        self.bytes -= freed;
    }

    /// How many it holds.
    #[must_use]
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// It holds none.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Bytes of its images decoded.
    #[must_use]
    pub fn bytes(&self) -> usize {
        self.bytes
    }

    /// Image `id` as a frame shows it now.
    #[must_use]
    pub fn view(&self, id: u32) -> Option<Image> {
        let e = self.entries.iter().find(|e| e.id == id)?;
        Some(match &e.state {
            State::Ready { w, h, rgba } => {
                Image { id, state: image_state::READY, w: *w, h: *h, rgba: Some(Arc::clone(rgba)) }
            }
            State::Failed => Image { id, state: image_state::FAILED, ..Image::default() },
            State::New | State::Queued(_) => Image { id, state: image_state::LOADING, ..Image::default() },
        })
    }

    /// The main thread, once a frame: the new images' decoding queued, the decoded ones taken (counted against the
    /// mod: past [`IMAGES_BYTES`] one fails), each failure logged once. `true` when an image a frame lists changed.
    pub fn frame(&mut self, mod_id: &str, from: &Sources<'_>) -> bool {
        let mut changed = false;
        let mut bytes = self.bytes;
        for e in &mut self.entries {
            // (twice in a fake game: the answer it decoded at once taken in the same frame)
            for _ in 0..if inline() { 2 } else { 1 } {
                match &e.state {
                    State::New => {
                        let work = match &e.source {
                            Source::Item(name) => Work::Item { name: name.clone(), icons: from.icons.cloned() },
                            Source::Map(name) => Work::Map { name: name.clone(), icons: from.icons.cloned() },
                            Source::MapIcon(name) => Work::MapIcon { name: name.clone(), icons: from.icons.cloned() },
                            Source::UiTexture(name) => {
                                Work::UiTexture { name: name.clone(), icons: from.icons.cloned() }
                            }
                            Source::File(_) => Work::File {
                                root: from.root.cloned(),
                                path: e.source.to_string(),
                                disk: Arc::clone(from.disk),
                            },
                        };
                        let job = Arc::new(Job { work, label: e.source.to_string(), answer: Mutex::new(None) });
                        // (a fake game's ([`set_inline`], `mod test`) decodes it here, its answer taken below in
                        //  this frame: a test sees the image ready or failed at the frame's end, never by the thread's luck)
                        let sent = if inline() {
                            let a = job.run();
                            *job.answer.lock().unwrap_or_else(PoisonError::into_inner) = Some(a);
                            true
                        } else {
                            decoder().is_some_and(|tx| {
                                tx.lock().unwrap_or_else(PoisonError::into_inner).send(Arc::clone(&job)).is_ok()
                            })
                        };
                        if sent {
                            e.state = State::Queued(Arc::new(JobRef(job)));
                        } else {
                            e.state = State::Failed;
                            "the game could not start its thread for images".clone_into(&mut e.why);
                            changed = true;
                        }
                    }
                    State::Queued(job) => {
                        let Some(a) = job.0.answer.lock().unwrap_or_else(PoisonError::into_inner).take() else {
                            continue;
                        };
                        changed = true;
                        match a {
                            Ok((w, h, px)) if bytes + px.len() > IMAGES_BYTES => {
                                e.why = format!(
                                    "the mod's images would come to {} bytes decoded, over the {IMAGES_BYTES} a mod's may (16 MiB)",
                                    bytes + px.len()
                                );
                                let _ = (w, h);
                                e.state = State::Failed;
                            }
                            Ok((w, h, px)) => {
                                bytes += px.len();
                                e.state = State::Ready { w, h, rgba: Arc::from(px) };
                            }
                            Err(why) => {
                                e.why = why;
                                e.state = State::Failed;
                            }
                        }
                    }
                    State::Ready { .. } | State::Failed => {}
                }
            }
            if matches!(e.state, State::Failed) && !e.told {
                e.told = true;
                host_sys::log::warn(&format!(
                    "script runtime: {mod_id}: its image {} is not shown: {}",
                    e.source, e.why
                ));
            }
        }
        self.bytes = bytes;
        changed
    }

    /// Whether [`ImageSet::frame`] has anything to do: an image to queue, one with the thread, or a failure not told.
    #[must_use]
    pub fn busy(&self) -> bool {
        self.entries.iter().any(|e| match e.state {
            State::New | State::Queued(_) => true,
            State::Failed => !e.told,
            State::Ready { .. } => false,
        })
    }

    /// (tests) Waits until no image of the set is with the thread any more (at most 5 s); the next
    /// [`ImageSet::frame`] takes the answers.
    pub fn settle(&self) {
        let t0 = std::time::Instant::now();
        while t0.elapsed() < std::time::Duration::from_secs(5) {
            let waiting = self.entries.iter().any(|e| match &e.state {
                State::Queued(j) => j.0.answer.lock().unwrap_or_else(PoisonError::into_inner).is_none(),
                _ => false,
            });
            if !waiting {
                return;
            }
            std::thread::sleep(std::time::Duration::from_millis(1));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::disk::MemDisk;

    #[test]
    fn a_src_is_a_png_inside_the_mods_folder() {
        assert!(path_ok("images/icon.png").is_ok());
        assert!(path_ok("A.PNG").is_ok());
        assert!(path_ok("/abs.png").unwrap_err().contains("no leading '/'"));
        assert!(path_ok("../up.png").unwrap_err().contains("\"..\""));
        assert!(path_ok("dir/").unwrap_err().contains("names a folder"));
        assert!(path_ok("a b.png").unwrap_err().contains("made of"));
        assert!(path_ok("pic.jpg").unwrap_err().contains("ends .png"));
        assert!(path_ok(&"a".repeat(260)).is_err());
    }

    #[test]
    fn an_image_is_one_a_file_and_capped_at_64() {
        let mut s = ImageSet::default();
        let a = s.get("a.png").unwrap();
        assert_eq!(s.get("a.png").unwrap(), a);
        for i in 1..IMAGES {
            s.get(&format!("i{i}.png")).unwrap();
        }
        assert!(s.get("one-more.png").unwrap_err().contains("64 images"));
        s.retain(&[a].into_iter().collect());
        assert_eq!(s.len(), 1);
        assert_eq!(s.view(a).map(|v| v.state), Some(image_state::LOADING));
    }

    #[test]
    fn a_missing_file_fails_and_is_shown_failed() {
        host_sys::fake::reset();
        let disk: Arc<dyn Disk> = Arc::new(MemDisk::new());
        let mut s = ImageSet::default();
        let id = s.get("none.png").unwrap();
        let root = PathBuf::from("/m");
        let from = Sources { root: Some(&root), disk: &disk, icons: None };
        s.frame("me/a", &from);
        s.settle();
        assert!(s.frame("me/a", &from));
        assert_eq!(s.view(id).map(|v| v.state), Some(image_state::FAILED));
        assert_eq!(s.bytes(), 0);
    }
}

#[cfg(test)]
mod more_tests {
    use super::*;
    use crate::disk::MemDisk;

    /// The game's icons, made up: a 2 x 1 icon for `Item_Bomb`, none for anything else; map pictures `Wide` (wider
    /// than an image may be) and `Thin` (one pixel across, too tall to halve), none of another name.
    struct Icons;
    impl ItemIcons for Icons {
        fn icon(&self, item: &str) -> Result<(u32, u32, Vec<u8>), String> {
            if item == "Item_Bomb" { Ok((2, 1, vec![9; 8])) } else { Err("the game has no icon of that name".into()) }
        }
        fn map_picture(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
            let side = IMAGE_SIDE as usize;
            match name {
                "Wide" => Ok((IMAGE_SIDE * 2 + 2, 4, vec![8; (side * 2 + 2) * 4 * 4])),
                "Thin" => Ok((1, IMAGE_SIDE + 1, vec![8; (side + 1) * 4])),
                _ => Err("the game has no map picture of that name".into()),
            }
        }
        fn map_icon(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
            match name {
                "MapIconChest_00" => Ok((3, 2, vec![5; 24])),
                "MapIconMargin_00" => Ok(margined()),
                // (its taken variant, made up: drawn at (4, 0) alone, out of the icon's own box)
                "MapIconMarginCheck_00" => {
                    let mut px = vec![0; 80];
                    px[4 * 4 + 3] = 255;
                    Ok((5, 4, px))
                }
                "MapIconHuge_00" => Ok((IMAGE_SIDE + 1, 1, vec![5; (IMAGE_SIDE as usize + 1) * 4])),
                "OcarinaMelodyIcon_00" => Ok((2, 2, vec![255; 16])),
                _ => Err("the game has no map icon of that name".into()),
            }
        }
        fn ui_texture(&self, name: &str) -> Result<(u32, u32, Vec<u8>), String> {
            // (drawn in a margin, as margined(): a UI texture is given whole, never cut to its drawn pixels)
            if name == "NextActionDot_00" {
                Ok(margined())
            } else {
                Err("the game has no UI texture of that name".into())
            }
        }
    }

    /// A made-up 5 x 4 icon drawn in a margin of transparent pixels: (1, 1) opaque, (3, 2) just drawn (alpha 33), (4, 3)
    /// faint (alpha 32, a margin's); every pixel's red its index.
    fn margined() -> (u32, u32, Vec<u8>) {
        let mut px: Vec<u8> = (0..20u8).flat_map(|i| [i, 0, 0, 0]).collect();
        for (at, a) in [(6, 255), (13, 33), (19, 32)] {
            px[at * 4 + 3] = a;
        }
        (5, 4, px)
    }

    #[test]
    fn a_map_icon_is_cut_to_the_box_of_its_drawn_pixels_and_its_frames() {
        let reds = |px: &[u8]| px.chunks(4).map(|p| p[0]).collect::<Vec<u8>>();
        let (w, h, px) = trimmed(5, 4, margined().2, None);
        assert_eq!((w, h), (3, 2), "x 1 to 3, y 1 to 2: the faint pixel left out");
        assert_eq!(reds(&px), [6, 7, 8, 11, 12, 13]);
        assert_eq!(trimmed(3, 2, vec![5; 24], None), (3, 2, vec![5; 24]), "one drawing nothing is left as it is");
        let full = [9u8, 9, 9, 255].repeat(4);
        assert_eq!(trimmed(2, 2, full.clone(), None), (2, 2, full), "and one drawn to its edges");
        // (a frame drawn at (4, 0): the box of both, x 1 to 4, y 0 to 2, so the icon lies as its frame's)
        let mut frame = vec![0; 80];
        frame[4 * 4 + 3] = 255;
        let (w, h, px) = trimmed(5, 4, margined().2, Some(&frame));
        assert_eq!((w, h), (4, 3));
        assert_eq!(reds(&px), [1, 2, 3, 4, 6, 7, 8, 9, 11, 12, 13, 14]);
        assert_eq!(trimmed(5, 4, frame.clone(), Some(&margined().2)).0, 4, "and the frame cut to the same box");
        assert_eq!(trimmed(5, 4, vec![0; 80], Some(&frame)).0, 1, "an icon drawing nothing: its frame's box");
    }

    #[test]
    fn a_ui_texture_of_the_list_is_read_whole_and_no_other_is() {
        host_sys::fake::reset();
        let disk: Arc<dyn Disk> = Arc::new(MemDisk::new());
        let icons: Arc<dyn ItemIcons> = Arc::new(Icons);
        let mut s = ImageSet::default();
        for bad in
            ["uiTexture:MapIconChest_00", "uiTexture:", "uiTexture:NextActionDot_01", "uiTexture:nextactiondot_00"]
        {
            assert!(s.get(bad).is_err() && ui_src_ok(bad).is_err(), "{bad}");
        }
        assert!(ui_src_ok("uiTexture:CmnBtnCursorLine_00").is_ok());
        let dot = s.get("uiTexture:NextActionDot_00").unwrap();
        assert_ne!(s.get("mapIcon:MapIconMargin_00").unwrap(), dot, "a map icon is another image");
        let gone = s.get("uiTexture:ValidItemBase_00").unwrap();
        let from = Sources { root: None, disk: &disk, icons: Some(&icons) };
        s.frame("me/a", &from);
        s.settle();
        assert!(s.frame("me/a", &from));
        let v = s.view(dot).unwrap();
        assert_eq!((v.state, v.w, v.h), (image_state::READY, 5, 4), "whole: a frame's pieces keep their places");
        assert_eq!(s.view(gone).unwrap().state, image_state::FAILED, "the game's reader has none of that name");
    }

    #[test]
    fn a_map_icon_is_read_through_the_games_reader_as_an_items_icon_is() {
        host_sys::fake::reset();
        let disk: Arc<dyn Disk> = Arc::new(MemDisk::new());
        let icons: Arc<dyn ItemIcons> = Arc::new(Icons);
        for bad in ["", "MapIcon Chest", "Ocarina-Melody"] {
            assert!(map_icon_ok(bad).is_err(), "{bad}");
        }
        assert!(map_icon_ok(&format!("MapIcon{}", "a".repeat(57))).is_err(), "64 bytes");
        let mut s = ImageSet::default();
        let note = s.get("mapIcon:OcarinaMelodyIcon_00").unwrap();
        let chest = s.get("mapIcon:MapIconChest_00").unwrap();
        assert_eq!(s.get("mapIcon:MapIconChest_00").unwrap(), chest, "one image an icon");
        assert_ne!(s.map("MapIconChest_00").unwrap(), chest, "a map picture of that name is another image");
        let (huge, none) = (s.get("mapIcon:MapIconHuge_00").unwrap(), s.get("mapIcon:MapIconNone_00").unwrap());
        let margin = s.get("mapIcon:MapIconMargin_00").unwrap();
        let framed = s.get("mapIcon:MapIconMargin_00/MapIconMarginCheck_00").unwrap();
        let taken = s.get("mapIcon:MapIconMarginCheck_00/MapIconMargin_00").unwrap();
        let misframed = s.get("mapIcon:MapIconMargin_00/MapIconChest_00").unwrap();
        let unframed = s.get("mapIcon:MapIconMargin_00/MapIconNone_00").unwrap();
        assert!(s.get("mapIcon:MapIconMargin_00/Chest Two").is_err() && s.get("mapIcon:MapIconMargin_00/").is_err());
        let grey = s.get("mapIcon:MapIconMargin_00/MapIconMarginCheck_00?grey").unwrap();
        assert_ne!(grey, framed, "its grey is an image of its own");
        for bad in ["mapIcon:?grey", "mapIcon:MapIconChest_00?grey?grey", "mapIcon:MapIconChest_00?gray"] {
            assert!(s.get(bad).is_err(), "{bad}");
        }
        let from = Sources { root: None, disk: &disk, icons: Some(&icons) };
        s.frame("me/a", &from);
        s.settle();
        assert!(s.frame("me/a", &from));
        let v = s.view(chest).unwrap();
        assert_eq!((v.state, v.w, v.h), (image_state::READY, 3, 2));
        let v = s.view(note).unwrap();
        assert_eq!((v.state, v.w, v.h), (image_state::READY, 2, 2), "another common texture: a song's note");
        let v = s.view(margin).unwrap();
        assert_eq!((v.state, v.w, v.h), (image_state::READY, 3, 2), "cut to its drawn part");
        for (id, what) in [(framed, "an icon"), (taken, "its taken variant")] {
            let v = s.view(id).unwrap();
            assert_eq!((v.state, v.w, v.h), (image_state::READY, 4, 3), "{what} cut to the box of both");
        }
        // (in grey: cut alike, each pixel's red, green and blue its luma (red i: 0.299 i rounded), alpha kept)
        let v = s.view(grey).unwrap();
        assert_eq!((v.state, v.w, v.h), (image_state::READY, 4, 3));
        let (coloured, greyed) = (s.view(framed).unwrap().rgba.unwrap(), v.rgba.unwrap());
        for (c, g) in coloured.chunks(4).zip(greyed.chunks(4)) {
            let l = ((299 * u32::from(c[0]) + 500) / 1000) as u8;
            assert_eq!(g, [l, l, l, c[3]], "{c:?}");
        }
        assert!(greyed.chunks(4).any(|g| g[0] > 0), "a red pixel is grey, not black");
        assert_eq!(s.view(misframed).map(|v| v.state), Some(image_state::FAILED), "a frame of another size");
        assert_eq!(s.view(unframed).map(|v| v.state), Some(image_state::FAILED), "a frame the game has not");
        assert_eq!(s.view(huge).map(|v| v.state), Some(image_state::FAILED), "an icon is never halved");
        assert_eq!(s.view(none).map(|v| v.state), Some(image_state::FAILED));
    }

    #[test]
    fn halving_averages_each_two_by_two_pixels_and_leaves_an_odd_edge_out() {
        let px: Vec<u8> = [[0, 0, 0, 255], [255, 255, 255, 255], [9; 4], [1, 2, 3, 4], [3, 2, 1, 0], [9; 4]].concat();
        let (w, h, out) = halve(3, 2, &px);
        assert_eq!((w, h), (1, 1));
        assert_eq!(out, [65, 65, 65, 129], "the four values' mean, rounded; the third column left out");
    }

    #[test]
    fn a_map_picture_is_read_through_the_games_reader_and_halved_until_it_fits() {
        host_sys::fake::reset();
        let disk: Arc<dyn Disk> = Arc::new(MemDisk::new());
        let icons: Arc<dyn ItemIcons> = Arc::new(Icons);
        let mut s = ImageSet::default();
        assert!(s.map("Wide Map").is_err() && s.map("").is_err() && s.map(&"a".repeat(64)).is_err());
        assert!(ui_src_ok("map:Wide").is_ok() && ui_src_ok("map:../x.png").is_err());
        let wide = s.get("map:Wide").unwrap();
        assert_eq!(s.map("Wide").unwrap(), wide, "one image a picture");
        assert_ne!(s.item("Wide").unwrap(), wide, "an item's icon of that name is another image");
        let (thin, none) = (s.map("Thin").unwrap(), s.map("Nowhere").unwrap());
        let from = Sources { root: None, disk: &disk, icons: Some(&icons) };
        s.frame("me/a", &from);
        s.settle();
        assert!(s.frame("me/a", &from));
        let v = s.view(wide).unwrap();
        assert_eq!(
            (v.state, v.w, v.h),
            (image_state::READY, IMAGE_SIDE / 2, 1),
            "halved twice, an odd column left out"
        );
        assert_eq!(v.rgba.as_deref(), Some(&vec![8u8; IMAGE_SIDE as usize / 2 * 4][..]));
        assert_eq!(s.view(thin).map(|v| v.state), Some(image_state::FAILED), "one pixel across: no halving fits it");
        assert_eq!(s.view(none).map(|v| v.state), Some(image_state::FAILED));
        assert_eq!(s.bytes(), IMAGE_SIDE as usize / 2 * 4);
        // (no reader of the game's pictures: it fails)
        let mut t = ImageSet::default();
        let m = t.map("Wide").unwrap();
        let bare = Sources { root: None, disk: &disk, icons: None };
        t.frame("me/a", &bare);
        t.settle();
        t.frame("me/a", &bare);
        assert_eq!(t.view(m).map(|v| v.state), Some(image_state::FAILED));
    }

    #[test]
    fn an_items_icon_is_read_through_the_games_reader() {
        host_sys::fake::reset();
        let disk: Arc<dyn Disk> = Arc::new(MemDisk::new());
        let icons: Arc<dyn ItemIcons> = Arc::new(Icons);
        let mut s = ImageSet::default();
        assert!(s.item("Item Bomb").is_err() && s.item("").is_err());
        let bomb = s.item("Item_Bomb").unwrap();
        assert_eq!(s.item("Item_Bomb").unwrap(), bomb, "one image an item");
        assert_ne!(s.get("Item_Bomb.png").unwrap(), bomb, "a file of that name is another image");
        let none = s.item("Item_Nothing").unwrap();
        let from = Sources { root: None, disk: &disk, icons: Some(&icons) };
        s.frame("me/a", &from);
        s.settle();
        assert!(s.frame("me/a", &from));
        let v = s.view(bomb).unwrap();
        assert_eq!((v.state, v.w, v.h), (image_state::READY, 2, 1));
        assert_eq!(s.view(none).map(|v| v.state), Some(image_state::FAILED));
        assert_eq!(s.bytes(), 8);
    }
}
