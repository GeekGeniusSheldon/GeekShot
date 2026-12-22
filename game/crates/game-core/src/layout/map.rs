//! The layout of the game's map screens (build e0f3ccfa): `UIMapMenuScreen`, which runs both the minimap and the pause
//! map's pages, its layout's panes, and the icons object it fills from a page of the maps file (`MapParam`).
//!
//! What each was found from (the lifted code of the build; a map-notes mod's code caves first named most of them):
//! - the screen: the page set-up (f_834012c0), the page load (f_8113b7a0: the page into the icons, then the floor the
//!   player is on into [`SCREEN_FLOOR`] and [`ICONS_FLOOR`], and the mirrored world into [`SCREEN_MIRRORED`]);
//! - the icons: the place icons' update (f_80222cf0, each drawn frame), the chests' (f_802276f0), the boss room's
//!   (f_80228c00), the tablets' (f_80228970) and the ticks' (f_80229040, a heart's flag f_80226290); a spot on the
//!   map is made a place in the icons' pane by f_80228b60 ([`ICONS_ORIGIN`] ... [`ICONS_ZOOM`]);
//! - the pools: the icons' constructor (f_80f9b1d0: the place slots, ten, and the names of the nine it clones) and the
//!   place list's (f_8113efe0, ten entries);
//! - a pane: as `game_core::pause_buttons` and the widescreen mod read them (its transform's columns, its size).

use crate::mem::Field;

// ---- the screen (UIMapMenuScreen; its vtable is the location `minimap.class`) ----

/// The screen's layout (a pointer).
pub const SCREEN_LAYOUT: Field<u64> = Field::new(0x28);
/// Its state: 0 closed, 1 opening, 2 open, 3 closing (`layout::menus::minimap::STATE`).
pub const SCREEN_STATE: Field<u8> = Field::new(0x1a6);
/// 0 while it is not drawn (`layout::menus::minimap::VISIBLE`): the player's Minimap switch, and the game's own during
/// loads, conversations and menus.
pub const SCREEN_VISIBLE: Field<u8> = Field::new(0x1a8);
/// Its icons object (a pointer): the page loaded and its icons.
pub const SCREEN_ICONS: Field<u64> = Field::new(0x390);
/// 1 while the pause map shows an area's page, 0 its world page.
pub const SCREEN_AREA_SHOWN: Field<u8> = Field::new(0x1360);
/// The floor the page was loaded at (the player's), as the page load set it.
pub const SCREEN_FLOOR: Field<i32> = Field::new(0x1364);
/// The floor the pause map shows (its floor tabs' choice).
pub const SCREEN_FLOOR_SHOWN: Field<i32> = Field::new(0x1368);
/// How many floors the page has.
pub const SCREEN_FLOOR_COUNT: Field<i32> = Field::new(0x136c);
/// The page's lowest floor (its floors are this one to this one + the count - 1).
pub const SCREEN_FLOOR_LOWEST: Field<i32> = Field::new(0x1370);
/// The floor tabs (a pointer to their array; tab `i` is the floor lowest + `i`).
pub const SCREEN_FLOOR_TABS: Field<u64> = Field::new(0x388);
/// ... how many.
pub const SCREEN_FLOOR_TAB_COUNT: Field<u32> = Field::new(0x380);
/// The most floor tabs the page has.
pub const FLOOR_TABS_MAX: u32 = 5;
/// 1 while it draws the minimap (the HUD's), 0 the pause map's page.
pub const SCREEN_IS_MINIMAP: Field<u8> = Field::new(0x2350);
/// The minimap's "may show here" latch: 0 while the game hides the minimap where Link is (in a grotto), its picture,
/// icons and frame faded out with the screen still open.
pub const SCREEN_MAY_SHOW: Field<u8> = Field::new(0x2356);
/// 1 while the world is drawn mirrored (the page load: a GameData bool, or the icons' mode 2): a spot's X is negated
/// on the map (f_80228b60).
pub const SCREEN_MIRRORED: Field<u8> = Field::new(0x2362);

/// The screen's states ([`SCREEN_STATE`]).
pub const STATE_OPENING: u8 = 1;
/// ... open.
pub const STATE_OPEN: u8 = 2;
/// ... closing.
pub const STATE_CLOSING: u8 = 3;

// ---- a layout and its panes ----

/// A layout's pane table (a pointer).
pub const LAYOUT_TABLE: Field<u64> = Field::new(0x80);
/// The table's file resource (a pointer).
pub const TABLE_RES: Field<u64> = Field::new(0xf8);
/// The table's first pane (a pointer to an array of [`PANE_STRIDE`] each).
pub const TABLE_FIRST_PANE: Field<u64> = Field::new(0x100);
/// The table's pane count.
pub const TABLE_COUNT: Field<u16> = Field::new(0x13c);
/// The pane the table's layout hangs under in the layout above it (0: none, the top layout's), the parent of its root
/// (its first pane).
pub const TABLE_PARENT_PANE: Field<u64> = Field::new(0x108);
/// The table's tree: one entry of [`TREE_STRIDE`] a pane, in the panes' order.
pub const TABLE_TREE: Field<u64> = Field::new(0x110);
/// One pane's entry in the tree.
pub const TREE_STRIDE: u64 = 8;
/// ... its parent's index in the table (the root's: [`TABLE_PARENT_PANE`] instead).
pub const TREE_PARENT: Field<u16> = Field::new(2);
/// A pane's table (a pointer).
pub const PANE_TABLE: Field<u64> = Field::new(0x18);
/// The most panes walked up from one: the layouts' panes nest far fewer deep.
pub const PANE_DEPTH_MAX: usize = 64;
/// The resource's pane names: one string pointer a pane, in the panes' order.
pub const RES_PANE_NAMES: Field<u64> = Field::new(0x20);
/// One pane's size in the array.
pub const PANE_STRIDE: u64 = 0xb0;
/// A pane's global transform: 12 floats, four columns of three (across, up, depth, then the translation), in the
/// layout's space (its middle 0, up positive).
pub const PANE_TRANSFORM: u64 = 0x28;
/// The transform's floats.
pub const PANE_TRANSFORM_FLOATS: usize = 12;
/// A pane's own width and height (two floats).
pub const PANE_SIZE: u64 = 0x58;
/// A pane's own scale, across and up: every map layer divides an icon's spot by its parent pane's before that pane
/// draws it.
pub const PANE_SCALE_X: Field<f32> = Field::new(0x60);
/// ... up.
pub const PANE_SCALE_Y: Field<f32> = Field::new(0x64);
/// The most panes a layout's table is read for.
pub const PANES_MAX: u16 = 1024;
/// The longest pane name read.
pub const PANE_NAME_MAX: usize = 48;

/// Every layout's canvas: 3840 x 2160 units, its middle the origin, up positive.
pub const CANVAS: [f32; 2] = [3840.0, 2160.0];

/// The map screen's layout (`MapMenu_00`: the minimap and the map page).
pub const MAP_LAYOUT: &str = "MapMenu_00";

/// The map layout's panes that code places or reads (the widescreen mod's rules, the map's clips), by name.
pub mod panes {
    /// The page's slide in as the pause menu changes pages.
    pub const MENU_IN: &str = "N_MenuIn_00";
    /// ... from the Threads of Time page.
    pub const IN_CHALLENGE: &str = "N_InChallenge_00";
    /// The page's title.
    pub const TITLE: &str = "T_MapTitle_00";
    /// The field's picture's frame.
    pub const PIC_FIELD: &str = "P_PicField_00";
    /// The field's group.
    pub const FIELD: &str = "N_Field_01";
    /// The page's button guide.
    pub const GUIDE: &str = "Pa_Guide_01";
    /// A dungeon page's floor list.
    pub const FLOOR_TABS: &str = "N_FloorTab_00";
    /// A dungeon page's key, compass and map icons.
    pub const ITEM_ICONS: &str = "N_ItemIcon_00";
    /// The map's icons' group (placed by code over the map).
    pub const ICONS: &str = "N_MapIcon_00";
    /// The map's icons' part.
    pub const ICONS_PART: &str = "Pa_MapIcon_00";
    /// The world map's part.
    pub const WORLD_MAP: &str = "Pa_WorldMap_00";
    /// The minimap's group as it moves in and out (the map, its markers and frame).
    pub const IN_OUT: &str = "N_InOut_00";
    /// The minimap's small-key counter.
    pub const KEY_SMALL: &str = "Pa_KeySmall_00";
    /// The dungeon's map on the map page.
    pub const DUNGEON_MAP: &str = "N_DungeonMap_00";
    /// The map's icons' clip.
    pub const CLIP_ICONS: &str = "S_MapIcon_00";
    /// The minimap's field's clip.
    pub const CLIP_FIELD_MINI: &str = "S_FieldMini_00";
}

/// The panes that clip the minimap's map, intersected: its icons' (a dungeon's square) and its field's. Not the
/// dungeon picture's (`S_MapTex_00`), which on a field can keep a dungeon's size while the field's icons are past it.
pub const MINIMAP_CLIPS: [&str; 2] = [panes::CLIP_ICONS, panes::CLIP_FIELD_MINI];
/// The panes that clip the pause map's: its icons' area (as large as the screen: [`PAUSE_AREA`] narrows it).
pub const PAUSE_CLIPS: [&str; 1] = [panes::CLIP_ICONS];
/// The pause map's parchment, where it shows the map (the area the mods' map UI and the cursor keep to), when the
/// layout has it drawn: the clip is narrowed to it first.
pub const PAUSE_AREA: [&str; 1] = ["P_TapestryMask_00"];
/// The pause map's own controls round its map, each drawn, by the side of the screen it is on: the clip ends at the
/// edge each faces the map with (the floor list's right edge, the item column's left, the button guide's top). The
/// `A_` panes are the controls' bounds (their `N_` groups are points: `N_FloorTab_00`'s rect is not the list's).
pub const PAUSE_LEFT: [&str; 2] = ["A_FloorTab_00", panes::TITLE];
/// ... on the right.
pub const PAUSE_RIGHT: [&str; 1] = ["A_DungeonItem_00"];
/// ... at the top: none of this layout's (the tab bar and the bottom's button hints are the pause menu's own layout,
/// not `MapMenu_00`: the panel's frame, `MenuOverlay_00`, which `map::imp`'s `menu_bars` reads them from).
pub const PAUSE_TOP: [&str; 0] = [];
/// ... at the bottom.
pub const PAUSE_BOTTOM: [&str; 1] = [panes::GUIDE];
/// A pane's flags: bit 0 drawn (f_8022aea0 sets it).
pub const PANE_FLAGS: Field<u8> = Field::new(0xa8);
/// The flags a pane is drawn with (f_81559dc0), each pane above it, up through the layouts it hangs in, with bit 0. A
/// layout's calculation (f_815461e0) skips a pane whose bit 0 is clear and every pane under it, in its layout and the
/// layouts hung under them: their transforms stay as they were.
pub const PANE_DRAWN: u8 = 0b11;

// ---- the icons object ----

/// The icons' place pool: the slots' count and their array (pointers to slots).
pub const ICONS_PLACE_SLOT_COUNT: Field<u32> = Field::new(0xe0);
/// ... the array.
pub const ICONS_PLACE_SLOTS: Field<u64> = Field::new(0xe8);
/// The chests' slots: count, array.
pub const ICONS_CHEST_SLOT_COUNT: Field<u32> = Field::new(0x78);
/// ... the array.
pub const ICONS_CHEST_SLOTS: Field<u64> = Field::new(0x80);
/// The ticks' slots: count, array.
pub const ICONS_TICK_SLOT_COUNT: Field<u32> = Field::new(0xb8);
/// ... the array.
pub const ICONS_TICK_SLOTS: Field<u64> = Field::new(0xc0);
/// The tablets' slots: count, array.
pub const ICONS_TABLET_SLOT_COUNT: Field<u32> = Field::new(0xc8);
/// ... the array.
pub const ICONS_TABLET_SLOTS: Field<u64> = Field::new(0xd0);
/// The boss room's slot (a pointer).
pub const ICONS_BOSS_SLOT: Field<u64> = Field::new(0xb0);
/// The pane the place icons are drawn in (a pointer: the icon update adds each slot's part to its children, +0x18).
pub const ICONS_PLACE_PARENT: Field<u64> = Field::new(0x58);
/// The names of the place slots the constructor clones (one fewer than the slots): count, array of [`NAME_STRIDE`].
pub const ICONS_SLOT_NAME_COUNT: Field<u32> = Field::new(0x140);
/// ... the array.
pub const ICONS_SLOT_NAMES: Field<u64> = Field::new(0x148);
/// The map's middle and its scale (f_80228b60): a spot `(x, -z)` on the map, offset by [`ICONS_OFFSET`], is placed
/// in the icons' pane at `((x - origin.x) * k, (origin.y + y) * k)`, `k = across * up / (scale * zoom)`.
pub const ICONS_ORIGIN_X: Field<f32> = Field::new(0x160);
/// ... origin.y.
pub const ICONS_ORIGIN_Y: Field<f32> = Field::new(0x168);
/// ... scale.
pub const ICONS_SCALE: Field<f32> = Field::new(0x16c);
/// ... across.
pub const ICONS_ACROSS: Field<f32> = Field::new(0x170);
/// ... zoom (handed to f_80228b60 by its callers).
pub const ICONS_ZOOM: Field<f32> = Field::new(0x174);
/// ... up.
pub const ICONS_UP: Field<f32> = Field::new(0x178);
/// The map's offset added to a spot's X and Z first.
pub const ICONS_OFFSET_X: Field<f32> = Field::new(0x460);
/// ... Z.
pub const ICONS_OFFSET_Z: Field<f32> = Field::new(0x464);
/// The chests: capacity, array of [`SPOT_STRIDE`], count.
pub const ICONS_CHEST_CAP: Field<u32> = Field::new(0x180);
/// ... the array.
pub const ICONS_CHESTS: Field<u64> = Field::new(0x188);
/// ... the count.
pub const ICONS_CHEST_COUNT: Field<i32> = Field::new(0x358);
/// The ticks (the Gold Skulltulas' and the Pieces of Heart's): capacity, array of [`TICK_STRIDE`], count.
pub const ICONS_TICK_CAP: Field<u32> = Field::new(0x1c0);
/// ... the array.
pub const ICONS_TICKS: Field<u64> = Field::new(0x1c8);
/// ... the count.
pub const ICONS_TICK_COUNT: Field<i32> = Field::new(0x368);
/// The tablets: capacity, array of [`SPOT_STRIDE`], count.
pub const ICONS_TABLET_CAP: Field<u32> = Field::new(0x1d0);
/// ... the array.
pub const ICONS_TABLETS: Field<u64> = Field::new(0x1d8);
/// ... the count.
pub const ICONS_TABLET_COUNT: Field<i32> = Field::new(0x36c);
/// The place icons (the facilities): capacity, array of [`PLACE_STRIDE`], count.
pub const ICONS_PLACE_CAP: Field<u32> = Field::new(0x1e0);
/// ... the array.
pub const ICONS_PLACES: Field<u64> = Field::new(0x1e8);
/// ... the count.
pub const ICONS_PLACE_COUNT: Field<i32> = Field::new(0x370);
/// The boss room's spot ([`SPOT_STRIDE`]'s first 0x18 bytes).
pub const ICONS_BOSS: u64 = 0x1f0;
/// 1 while the page has a boss room.
pub const ICONS_HAS_BOSS: Field<i32> = Field::new(0x374);
/// The boss room's floor.
pub const ICONS_BOSS_FLOOR: Field<i32> = Field::new(0x38c);
/// The floor shown, while [`ICONS_HAS_FLOORS`].
pub const ICONS_FLOOR: Field<i32> = Field::new(0x388);
/// The page's name (a pointer to its string): the maps file's key, the map's name.
pub const ICONS_PAGE_NAME: Field<u64> = Field::new(0x2c0);
/// 1 while the page has floors (a dungeon's).
pub const ICONS_HAS_FLOORS: Field<u8> = Field::new(0x458);
/// The player holds the page's compass.
pub const ICONS_COMPASS: Field<u8> = Field::new(0x45b);
/// Not 0 on the pause map, 0 on the minimap.
pub const ICONS_PAUSE: Field<u8> = Field::new(0x45c);
/// The player holds the page's map (the chests, the tablets and the boss room are drawn only with it and the compass).
pub const ICONS_MAP_HELD: Field<u8> = Field::new(0x45d);

/// A chest's or a tablet's entry: a spot, then the game's own bytes.
pub const SPOT_STRIDE: u64 = 0x20;
/// A tick's entry.
pub const TICK_STRIDE: u64 = 200;
/// A place icon's entry.
pub const PLACE_STRIDE: u64 = 0xc0;
/// In a spot (a chest's, a tablet's, a place's, a tick's, the boss room's): its placement's id.
pub const SPOT_ID: Field<u64> = Field::new(0);
/// ... its X (metres).
pub const SPOT_X: Field<f32> = Field::new(8);
/// ... its Y.
pub const SPOT_Y: Field<f32> = Field::new(0xc);
/// ... its Z.
pub const SPOT_Z: Field<f32> = Field::new(0x10);
/// ... its floor (a chest's, a tablet's, a place's; a tick's is [`TICK_FLOOR`]).
pub const SPOT_FLOOR: Field<i32> = Field::new(0x14);
/// A tick's kind.
pub const TICK_KIND: Field<u32> = Field::new(0x14);
/// A tick's floor.
pub const TICK_FLOOR: Field<i32> = Field::new(0x18);
/// A tick drawn hidden, which the game honours only for a heart's kind ([`TICK_HEART`]).
pub const TICK_INVISIBLE: Field<u8> = Field::new(0xc0);
/// A Piece of Heart's placement that the save keeps it taken by: its actor's ([`TAKEN_BY_ACTOR`]) or the chest it is in
/// ([`TAKEN_BY_CHEST`]). (A Gold Skulltula is kept taken by its own id, [`SPOT_ID`].)
pub const TICK_ACTOR: Field<u64> = Field::new(0x20);
/// How the save keeps a Piece of Heart taken: [`TAKEN_BY_ACTOR`], [`TAKEN_BY_CHEST`], else by the Bool named
/// [`TICK_NAME`].
pub const TICK_TAKEN_BY: Field<i32> = Field::new(0x28);
/// A Piece of Heart's Bool's name (a pointer to its string, kept in the entry: [`TICK_NAME_INLINE`]), cut at its room
/// less one byte.
pub const TICK_NAME: Field<u64> = Field::new(0x30);
/// The name's own bytes in the entry.
pub const TICK_NAME_INLINE: u64 = 0x3c;
/// The name's room in the entry.
pub const TICK_NAME_ROOM: u32 = 0x80;
/// Kept taken by its actor's Bool64bitKey flag.
pub const TAKEN_BY_ACTOR: i32 = 0;
/// Kept taken by the Bool of the chest it is in (`IsTreasureBoxOpen.<the chest's id>`).
pub const TAKEN_BY_CHEST: i32 = 1;
/// A Piece of Heart's tick.
pub const TICK_HEART: u32 = 6;
/// A Gold Skulltula's tick.
pub const TICK_SKULL: u32 = 7;
/// A place's type (the map's icon picture, `Facility`'s `IconType`).
pub const PLACE_TYPE: Field<i32> = Field::new(0x18);
/// A place's name (a pointer to its string, kept in the entry: [`PLACE_NAME_INLINE`]). An empty name is always drawn;
/// another only once its place is found: the Bool it names set (and [`CARPENTERS_LEFT`] not 0, for
/// [`CARPENTER_TYPES`]).
pub const PLACE_NAME: Field<u64> = Field::new(0x20);
/// ... its room.
pub const PLACE_NAME_CAP: Field<u32> = Field::new(0x28);
/// The name's own bytes in the entry.
pub const PLACE_NAME_INLINE: u64 = 0x2c;
/// The name's room in the entry.
pub const PLACE_NAME_ROOM: u32 = 0x80;
/// The name's last byte in the entry (a terminator).
pub const PLACE_NAME_END: u64 = 0xab;
/// The entry's last two words (cleared by the page load's fill).
pub const PLACE_TAIL: u64 = 0xb0;
/// The place types of Gerudo's Fortress' carpenters, drawn only while [`CARPENTERS_LEFT`] is not 0 too.
pub const CARPENTER_TYPES: std::ops::RangeInclusive<i32> = 35..=38;
/// The Int `GerudoFortress_Meet_FourCarpenter_NumOfCarpenterHelped_02` (MurmurHash3 of its name, as the game names it):
/// the carpenters not helped yet, 4 down to 0.
pub const CARPENTERS_LEFT: u32 = 0x6a46_6d6b;

/// A slot: its part (a layout part, a pointer).
pub const SLOT_PART: Field<u64> = Field::new(0x20);
/// ... 1 while shown.
pub const SLOT_SHOWN: Field<u8> = Field::new(0x2a);
/// In a place slot's part: the pane its icon is drawn in.
pub const PLACE_PART_PANE: u64 = 0xe00;
/// A part's layout, whose root pane `map.paneRoot` gives (the part + this).
pub const PART_LAYOUT: u64 = 0x40;
/// The pane a chest's pictures are drawn at, in its slot's part: its picture's middle is that pane's origin.
pub const CHEST_PANES: &[&str] = &["N_Treasure_00"];
/// ... a tick's.
pub const TICK_PANES: &[&str] = &["N_Collect_00"];
/// ... a place's (moved off its spot for the Magic Bean seller's type).
pub const PLACE_PANES: &[&str] = &["N_IsMiniMap_00"];
/// ... a tablet's (moved off its spot by its water level).
pub const TABLET_PANES: &[&str] = &["N_Icon_00"];
/// ... the boss room's: its face beside its door, the open door's or the locked one's, the one drawn.
pub const BOSS_PANES: &[&str] = &["N_OpenDoor_00", "N_LockDoor_00"];
/// The place icon's picture pane, in its part.
pub const ICON_PICTURE_PANE: &str = "P_Icon_01";
/// ... its shadow's pane.
pub const ICON_SHADOW_PANE: &str = "P_Icon_00";
/// What `map.paneTextures` gives for a picture pane: its textures (a pointer, the first argument of `map.paneBind`).
pub const PANE_TEXTURES: Field<u64> = Field::new(0x20);
/// ... in them: the resources they find textures in, by name (a pointer).
pub const TEXTURES_RESOURCES: Field<u64> = Field::new(8);
/// ... their class's find by name `(resources, &found, name)`: the vtable's entry.
pub const RESOURCES_FIND_ENTRY: u64 = 0x18;
/// What the find writes: the texture's handle (all ones: none), then its width and height (32 bits each).
pub const FOUND_SIZE: u64 = 0x10;
/// ... the width.
pub const FOUND_WIDTH: u64 = 8;
/// ... the height.
pub const FOUND_HEIGHT: u64 = 0xc;
/// The texture map a picture pane's texture is bound at.
pub const PANE_TEXMAP: u64 = 0;
/// The game's done look of a map picture: `<name>Check` before its number (`MapIconCollectHeartPieceCheck_00`).
pub const CHECK_WORD: &str = "Check";
/// The game's check mark (`OptionCheckMark_00`). On a place icon's shadow pane it does not show (seen in game,
/// 2026-12-13): a game picture with no checked one of its own is drawn done as it is.
pub const DONE_MARK: &str = "OptionCheckMark_00";
/// `map.floorRequest`'s second argument: the change animated, as the floor tabs ask it.
pub const FLOOR_REQUEST_ANIMATED: u64 = 1;

/// A name of the clones' list: a pointer to its bytes, its room, its bytes.
pub const NAME_STRIDE: u64 = 0x50;
/// ... the pointer.
pub const NAME_PTR: Field<u64> = Field::new(0);
/// ... its room.
pub const NAME_CAP: Field<u32> = Field::new(8);
/// ... where its bytes start.
pub const NAME_INLINE: u64 = 0xc;
/// ... its room.
pub const NAME_ROOM: u32 = 0x40;
/// ... its last byte.
pub const NAME_END: u64 = 0x4b;

/// How many places, and place slots, the game makes room for (the constructors' unrolled ten).
pub const GAME_PLACES: u32 = 10;

// ---- the pools' sites (map.placeList*, map.placeSlots*, map.slotNames*) ----

/// `map.placeListSize`: the place list's allocation size, made by `mov w1, #0x780` (f_8113efe0).
pub const PLACE_LIST_SIZE_REG: usize = 1;
/// `map.placeListCount`: the list's capacity about to be stored (`mov w8, #0xa`), the array in x0.
pub const PLACE_LIST_COUNT_REG: usize = 8;
/// ... the array.
pub const PLACE_LIST_ARRAY_REG: usize = 0;
/// `map.placeSlotsSize` and `map.placeSlotsSizeOther`: the place slots' array's size (`mov w1, #0x50`, f_80f9b1d0).
pub const PLACE_SLOTS_SIZE_REG: usize = 1;
/// `map.placeSlotsCount`: the slots' count about to be stored (`mov w8, #0xa`).
pub const PLACE_SLOTS_COUNT_REG: usize = 8;
/// `map.slotNamesSize` and `map.slotNamesSizeOther`: the clones' names' array size (`mov w1, #0x2d0`).
pub const SLOT_NAMES_SIZE_REG: usize = 1;
/// `map.slotNamesCount`: the names' count about to be stored (`mov w8, #9`), the array in x0.
pub const SLOT_NAMES_COUNT_REG: usize = 8;
/// ... the array.
pub const SLOT_NAMES_ARRAY_REG: usize = 0;

// ---- the overrides' sites ----

/// `map.chestShown` (after the chest loop's `ldrb w9, [x19, #0x45b]`): the icons (x19), the chest's index (x23),
/// the map held (w8) and the compass (w9); both not 0 draws it.
pub const CHEST_ICONS_REG: usize = 19;
/// ... the index.
pub const CHEST_INDEX_REG: usize = 23;
/// ... the map held.
pub const CHEST_MAP_REG: usize = 8;
/// ... the compass.
pub const CHEST_COMPASS_REG: usize = 9;
/// `map.chestDone` (after `strb w8, [x9, #0x18]`): the chest's entry (x9), its opened byte ([`CHEST_OPENED`]) just
/// stored from its flag, read back for its icon's opened look.
pub const CHEST_DONE_ENTRY_REG: usize = 9;
/// A chest's entry's opened byte (the chests' update stores its flag there each frame; 1 draws the opened look).
pub const CHEST_OPENED: Field<u8> = Field::new(0x18);
/// `map.bossShown` (after `ldrb w9, [x0, #0x45b]`): the icons (x0) and the compass (w9).
pub const BOSS_ICONS_REG: usize = 0;
/// ... the compass.
pub const BOSS_COMPASS_REG: usize = 9;
/// `map.tabletsShown` (after `ldrb w8, [x22, #0x45b]`): the icons (x22) and the compass (w8).
pub const TABLETS_ICONS_REG: usize = 22;
/// ... the compass.
pub const TABLETS_COMPASS_REG: usize = 8;
/// `map.minimapTicks` (after `ldrb w8, [x19, #0x45c]`): the icons (x19) and the pause byte (w8): 0 leaves the
/// ticks off the minimap.
pub const MINIMAP_TICKS_ICONS_REG: usize = 19;
/// ... the pause byte.
pub const MINIMAP_TICKS_REG: usize = 8;
/// `map.placeShown` (before the found test of a place of a name; a non-zero answer jumps to the drawn path, as a name
/// whose first byte is 0 does): the icons (x19) and the place's index (x24).
pub const PLACE_SHOWN_ICONS_REG: usize = 19;
/// ... the place's index.
pub const PLACE_SHOWN_INDEX_REG: usize = 24;
/// `map.placeBadges` (the `bl` setting a place slot's badge animation, `[slot + 0x58]`, to s0: the count of the
/// place's prize hearts, `HeartPieceHash0/1` at [`PLACE_TAIL`], that are ticks collected): the icons (x19) and the
/// place's index (x24).
pub const BADGES_ICONS_REG: usize = 19;
/// ... the place's index.
pub const BADGES_INDEX_REG: usize = 24;
/// `map.totals*`: the counters' GameData bool read (the manager x0, the answer's byte x1, the bool's hash w2).
pub const TOTALS_OUT_REG: usize = 1;

// ---- Navi's voice (navi.voiceTick) ----

/// The voice tick's argument (x0) leads to Navi's voice object: `x0 -> +8 -> +8 -> +0x1f0 -> +0x270 -> +0x68`.
pub const NAVI_PATH: [u64; 5] = [8, 8, 0x1f0, 0x270, 0x68];
/// What f_8045fbd0 (the voice, the cell of the line's name, 1) hands back through x8.
pub const NAVI_RESULT_SIZE: u64 = 0x10;
/// The mode that plays a line.
pub const NAVI_PLAY_MODE: u64 = 1;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_entries_hold_their_fields() {
        assert!(SPOT_FLOOR.offset() + 4 <= SPOT_STRIDE);
        assert!(CHEST_OPENED.offset() < SPOT_STRIDE && CHEST_OPENED.offset() >= SPOT_FLOOR.offset() + 4);
        // (a place entry's fields as `write_places` fills them, in order and apart)
        let place = [
            (SPOT_ID.offset(), 8),
            (SPOT_X.offset(), 4),
            (SPOT_Z.offset(), 4),
            (SPOT_FLOOR.offset(), 4),
            (PLACE_TYPE.offset(), 4),
            (PLACE_NAME.offset(), 8),
            (PLACE_NAME_CAP.offset(), 4),
        ];
        for w in place.windows(2) {
            assert!(w[0].0 + w[0].1 <= w[1].0, "{w:?}");
        }
        assert!(PLACE_NAME_CAP.offset() + 4 <= PLACE_NAME_INLINE);
        assert!(TICK_INVISIBLE.offset() < TICK_STRIDE);
        let tick = [
            (SPOT_ID.offset(), 8),
            (TICK_KIND.offset(), 4),
            (TICK_FLOOR.offset(), 4),
            (TICK_ACTOR.offset(), 8),
            (TICK_TAKEN_BY.offset(), 4),
            (TICK_NAME.offset(), 8),
            (TICK_NAME_INLINE, u64::from(TICK_NAME_ROOM)),
            (TICK_INVISIBLE.offset(), 1),
        ];
        for w in tick.windows(2) {
            assert!(w[0].0 + w[0].1 <= w[1].0, "{w:?}");
        }
        assert_eq!(PLACE_NAME_INLINE + u64::from(PLACE_NAME_ROOM) - 1, PLACE_NAME_END);
        assert_eq!(PLACE_TAIL + 16, PLACE_STRIDE);
        assert_eq!(NAME_INLINE + u64::from(NAME_ROOM) - 1, NAME_END);
        const { assert!(NAME_END < NAME_STRIDE) };
        assert!(PANE_TRANSFORM + 4 * PANE_TRANSFORM_FLOATS as u64 <= PANE_SIZE);
    }

    #[test]
    fn the_names_hash_as_the_game_names_them() {
        assert_eq!(crate::flags::hash(b"GerudoFortress_Meet_FourCarpenter_NumOfCarpenterHelped_02"), CARPENTERS_LEFT);
    }
}
