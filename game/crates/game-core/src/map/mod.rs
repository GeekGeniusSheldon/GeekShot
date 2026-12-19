//! The game's map screens, typed: the pause map and the minimap, the marker layers mods draw on them, the game's own
//! map icons, where things are on screen, and the map cursor.
//!
//! One `UIMapMenuScreen` runs both the minimap and the pause map's pages. Its sites (page set-up, page loaded into
//! the icons, the icon update each drawn frame, the icon-type setter) are core sites in `game/sites/sites.toml`; this
//! module owns their engine callbacks and every offset they use (in [`crate::layout::map`]).
//!
//! This file is the contract the API services (`api::services::map`), the UI's map surface and the modtool fake game
//! build against. Every function here is cheap and never blocks: state is gathered by the sites and the frame step,
//! and the per-frame icon work runs in the icon-update site only while something needs it (a layer with markers on
//! the shown page, an override, or the cursor).
//!
//! Positions on a page are in the page's own map space (`xz`, metres on the game's map, as `content.read.mapFrame`
//! places a page over the world). Screen positions are HUD pixels, as `ui.screen()` measures the screen.

/// Which map screen.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum MapKind {
    /// The pause menu's map page (area or world view).
    Pause,
    /// The minimap in the HUD.
    Minimap,
}

/// The pause map's view.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MapView {
    /// One area's page (where icons are).
    Area,
    /// The world map page.
    World,
}

/// A map screen as it is this frame.
#[derive(Debug, Clone, PartialEq)]
pub struct Screen {
    /// Which screen.
    pub kind: MapKind,
    /// The MapParam page loaded into it (`"Field"`, a dungeon's page); empty while none is loaded.
    pub page: String,
    /// The floor shown, for pages with floors.
    pub floor: Option<i32>,
    /// The pause map's view (the minimap's is always `Area`).
    pub view: MapView,
    /// Drawn this frame (the icon update ran within the last two frames).
    pub open: bool,
}

/// What changed on a map screen since the last frame step, for `map.changed`.
#[derive(Debug, Clone, PartialEq)]
pub struct ScreenChange {
    /// The screen as it is now.
    pub now: Screen,
    /// `None` when the screen did not exist before.
    pub was: Option<Screen>,
}

/// A marker's picture.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
pub enum Picture {
    /// One of the game's common UI textures by its name (`"MapIconTreasure_00"`, `"OcarinaMelodyIcon_00"`), at most
    /// [`MAX_PICTURE_NAME`] bytes; its shadow is its name with `Sh` before its number (`MapIconTreasureSh_00`) when
    /// the game has one.
    Game(String),
    /// A mod's PNG, by the host texture key the UI's image loader gave it (loaded at run time, no restart).
    Texture(u64),
}

/// Where a marker sits.
#[derive(Debug, Clone, PartialEq)]
pub struct Spot {
    /// The MapParam page.
    pub page: String,
    /// On the page, by the world's X and Z (metres, as the game places its own icons).
    pub xz: [f32; 2],
    /// `None` = every floor.
    pub floor: Option<i32>,
}

/// A marker's state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MarkerState {
    /// Drawn with its picture.
    Todo,
    /// Drawn with its done look.
    Done,
    /// Not drawn (kept, with its spot).
    Hidden,
}

/// One marker of a layer.
#[derive(Debug, Clone, PartialEq)]
pub struct Marker {
    /// The layer's own id for it (unique in the layer).
    pub id: String,
    /// Where it sits.
    pub spot: Spot,
    /// Its picture.
    pub picture: Picture,
    /// Shown instead of `picture` when done; with none, `picture` with the game's done tick over it.
    pub done_picture: Option<Picture>,
    /// To do, done or hidden.
    pub state: MarkerState,
    /// Drawn on the pause map.
    pub on_pause: bool,
    /// Drawn on the minimap.
    pub on_minimap: bool,
    /// 1.0 = the game's own icon size.
    pub scale: f32,
    /// Its heart badges, as the game draws on a place with prize hearts (at most [`MAX_BADGES`]; none, none drawn).
    pub badges: Vec<Badge>,
    /// Drawn with its picture's shadow (the place icon's shadow pane); `false`, the pane hidden.
    pub shadow: bool,
}

/// One heart badge on a marker, as the game draws for a place's prize heart.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Badge {
    /// Drawn collected.
    pub done: bool,
}

/// The badges a marker has at most: a place entry's prize hearts (`HeartPieceHash0`, `HeartPieceHash1`).
pub const MAX_BADGES: usize = 2;

/// The longest name of a marker's game picture, bytes ([`Picture::Game`]): the icon update binds none longer, and the
/// API refuses one.
pub const MAX_PICTURE_NAME: usize = 55;

/// A layer's key: the owning mod's index and the layer's name.
#[derive(Debug, Clone, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct LayerKey {
    /// The owning mod's number (the services', never reused in a run).
    pub owner: u32,
    /// The layer's name, the mod's own.
    pub name: String,
    /// Draw order between layers (lower first); ties by owner then name.
    pub order: i32,
}

/// Markers a page holds, every mod's layers together (the API's `LimitError` names it).
pub const MAX_MARKERS_PER_PAGE: usize = 512;
/// Layers a mod holds (the API's `LimitError` names it).
pub const MAX_LAYERS_PER_MOD: usize = 32;

/// A game icon kind the API names.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum GameIconKind {
    /// A treasure chest.
    Chest,
    /// A Gold Skulltula's tick.
    Skull,
    /// A heart's tick.
    Heart,
    /// The boss room.
    Boss,
    /// A tablet.
    Tablet,
    /// A place (a shop, a facility).
    Facility,
    /// Any other.
    Other,
}

/// One of the game's own icons on a page.
#[derive(Debug, Clone, PartialEq)]
pub struct GameIcon {
    /// What it is.
    pub kind: GameIconKind,
    /// The placement's id (16 hex digits) when the icon is of one.
    pub placement: Option<String>,
    /// Where it sits.
    pub spot: Spot,
    /// Shown now (after overrides).
    pub shown: bool,
    /// The game draws it as done (ticked, opened).
    pub done: bool,
    /// Where the screen showing its page draws it now, on the page as `spot.xz`: its picture's middle, which is off its
    /// spot for the boss room (its face beside its door), the Water Temple's tablets and the Magic Bean seller. `None`
    /// while no screen draws it.
    pub drawn: Option<[f32; 2]>,
}

/// How an override shows an icon.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Show {
    /// As the game decides (the compass and the like).
    Game,
    /// Always shown.
    Always,
    /// Never shown.
    Never,
}

/// What an override selects.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
pub enum IconSelector {
    /// Every icon of a kind.
    Kind(GameIconKind),
    /// One placement's icon.
    Placement(String),
}

/// An override of the game's own icons, held by the mod with the `map.game-icons` claim.
#[derive(Debug, Clone, PartialEq)]
pub struct Override {
    /// The icons it is of.
    pub select: IconSelector,
    /// Whether they show.
    pub show: Show,
    /// Force the done look on or off; `None` leaves it to the game.
    pub done: Option<bool>,
    /// The screen it is drawn on; `None`, both.
    pub on: Option<MapKind>,
}

/// What the map cursor is on.
#[derive(Debug, Clone, PartialEq)]
pub enum Target {
    /// A marker of a mod's layer.
    Marker {
        /// Its layer.
        layer: LayerKey,
        /// Its id in the layer.
        id: String,
    },
    /// One of the game's own icons.
    Game(GameIcon),
}

/// The map cursor's events since the last frame step.
#[derive(Debug, Clone, PartialEq)]
pub enum CursorEvent {
    /// The cursor's target changed (`None`: on nothing).
    Focused(Option<Target>),
    /// Confirm or a click on a target.
    Chosen(Target),
}

/// A rectangle in HUD pixels.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Rect {
    /// Left.
    pub x: f32,
    /// Top.
    pub y: f32,
    /// Width.
    pub w: f32,
    /// Height.
    pub h: f32,
}

/// Where a map screen's map is drawn this frame, for the UI's map surface: its clip and the page→screen transform.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Placement {
    /// The map's visible area.
    pub clip: Rect,
    /// screen = origin + xz * scale (the map is never rotated).
    pub origin: [f32; 2],
    /// Pixels a metre, in x and in z.
    pub scale: [f32; 2],
    /// 0..1 while the screen fades or slides in or out.
    pub alpha: f32,
}

/// A page's frame in the world, as the maps' files place it (`content.read.mapFrame`, `content.read.mapParam`): what
/// [`page_at`] finds a point's page and floor by.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct PageFrame {
    /// The world's X at the page picture's two edges (either order).
    pub x: [f32; 2],
    /// The world's Z at its two other edges (either order).
    pub z: [f32; 2],
    /// Its floors (the map screen's numbers: 0 is 1F, -1 B1) and the height each starts at (`Floor[].TransY`); empty
    /// for a page with no floors.
    pub floors: Vec<(i32, f32)>,
}

mod imp;

pub use imp::*;
