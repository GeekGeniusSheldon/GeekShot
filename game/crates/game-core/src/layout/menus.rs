//! The layout the menus' mouse reads: the menu screens and their buttons, the pause menu's panes, Key Items' page, the
//! map page's floors, and the functions of the game's it calls (the functions are all of build e0f3ccfa; the screens'
//! vtables are named locations, so each build reads its own and a build the table names none for matches nothing).

use guest::GameFn;

use crate::locations::Location;
use crate::mem::Field;

// ---- the screens, by vtable ----

/// The pause menu's own screen (`PlusMenu_00`). The panel frame also runs on the Map and the other panel pages.
#[must_use]
pub fn pause_screen_vtable() -> u64 {
    Location::saves_pauseMenuVtable.addr()
}
/// The screens that stop Sprint.
#[must_use]
pub fn sprint_menu_vtables() -> [u64; 4] {
    [pause_screen_vtable(), panel_frame_vtable(), key_items_vtable(), threads_vtable()]
}
/// The R button's item choice (N_SlideList_00: a carousel of the items in a row, shown while R is held in play).
#[must_use]
pub fn item_choice_vtable() -> u64 {
    Location::menu_itemChoiceVtable.addr()
}
/// The panel's frame (Key Items, Threads of Time and the Map; it runs under the pause menu too): the Map page has no
/// screen of its own, so the frame running alone is the Map page.
#[must_use]
pub fn panel_frame_vtable() -> u64 {
    Location::saves_pauseOverlayVtable.addr()
}
/// Key Items' screen (the panel's page 0), running only while it is shown.
#[must_use]
pub fn key_items_vtable() -> u64 {
    Location::menu_keyItemsVtable.addr()
}
/// Threads of Time's screen (page 1; its list of threads: N_SlideList_00, the framework's buttons).
#[must_use]
pub fn threads_vtable() -> u64 {
    Location::menu_threadsVtable.addr()
}
/// The game's HUD screen (the songs' icons, its 30 Pa_MelodyIcon_00; it runs through the play): it holds the map
/// page's floors.
#[must_use]
pub fn hud_screen_vtable() -> u64 {
    Location::minimap_class.addr()
}
/// The title's screen: it updates on the title screen and the file select, and not in the opening movie, a load, play or
/// the pause menu.
#[must_use]
pub fn title_screen_vtable() -> u64 {
    Location::menu_titleScreenVtable.addr()
}

// ---- for a test's fake build ----

/// The menu screens' classes of a test's fake build, made from one base address so a test can be a different build by
/// moving the base. These are not the game's addresses: what a test shows with them is that the menus read the table,
/// not that they remember one build.
#[cfg(any(test, feature = "fake"))]
#[derive(Debug, Clone, Copy)]
pub struct FakeClasses {
    /// The pause menu's body page (`PlusMenu_00`).
    pub pause_body: u64,
    /// The pause menu's overlay (`MenuOverlay_00`).
    pub pause_overlay: u64,
    /// The save/load system overlay.
    pub system_overlay: u64,
    /// The Key Items page.
    pub key_items: u64,
    /// The Threads of Time page.
    pub threads: u64,
    /// The R button's item choice carousel.
    pub item_choice: u64,
    /// The title and file select screen.
    pub title_screen: u64,
    /// The HUD's screen (also the pause menu's map).
    pub hud_screen: u64,
}

/// Load one build's classes into the table the menus read, and hand them back for the test's fake screens: a test
/// that only needs the table loaded can ignore what comes back.
/// (`base`: an address the fake host has memory at, well clear of the game's range)
#[cfg(any(test, feature = "fake"))]
pub fn fake_classes(base: u64) -> FakeClasses {
    let c = FakeClasses {
        pause_body: base,
        pause_overlay: base + 0x80,
        system_overlay: base + 0x100,
        key_items: base + 0x180,
        threads: base + 0x200,
        item_choice: base + 0x280,
        title_screen: base + 0x300,
        hud_screen: base + 0x380,
    };
    for (l, v) in [
        (Location::saves_pauseMenuVtable, c.pause_body),
        (Location::saves_pauseOverlayVtable, c.pause_overlay),
        (Location::saves_overlayVtable, c.system_overlay),
        (Location::menu_keyItemsVtable, c.key_items),
        (Location::menu_threadsVtable, c.threads),
        (Location::menu_itemChoiceVtable, c.item_choice),
        (Location::menu_titleScreenVtable, c.title_screen),
        (Location::minimap_class, c.hud_screen),
    ] {
        crate::locations::fake::set(l, v);
    }
    c
}

// ---- a screen ----

/// A screen's list of entries: its head node (a node equal to it ends the list).
pub const SCREEN_LIST_HEAD: u64 = 136;
/// ... its first node.
pub const SCREEN_LIST_FIRST: Field<u64> = Field::new(144);
/// ... an entry's offset from its node.
pub const SCREEN_LIST_OFFSET: Field<i32> = Field::new(156);
/// A list node's next node.
pub const NODE_NEXT: Field<u64> = Field::new(8);
/// An entry's button.
pub const ENTRY_BUTTON: Field<u64> = Field::new(24);
/// A screen's UI controller; its +96 the focus manager.
pub const SCREEN_CONTROLLER: Field<u64> = Field::new(32);
/// The UI controller's focus manager.
pub const CONTROLLER_FOCUS: Field<u64> = Field::new(96);
/// A screen's layout (its panes looked up by name).
pub const SCREEN_LAYOUT: Field<u64> = Field::new(40);

/// Key Items' screen: the page's key buffer (a pointer to the text of the item chosen).
pub const KEYS_BUFFER: u64 = 760;
/// ... its room.
pub const KEYS_ROOM: Field<i32> = Field::new(768);
/// ... the page's mode (0 browsing, 1 an item's details shown).
pub const KEYS_MODE: Field<i32> = Field::new(840);

/// The HUD screen: the map page's floors, three `i32`s: the floor chosen (2F 1, 1F 0, B1 -1), how many floors, the
/// lowest (found by a search of memory in Lord Jabu-Jabu's Belly).
pub const HUD_FLOORS: u64 = 0x1368;

// ---- a pane and a button ----

/// The tab bars across the top (the pause menu's pages, and the panel's: Key Items, Threads of Time, Map) in the layout's
/// units, y up from the screen's centre: from here to the top edge (1080), as measured from the menus as drawn. Their
/// tabs' panes have no box of their own to read (`Pa_Category_*`: parts with no size), so the tabs' clicks and the map's
/// area (`map::placement`) take this.
pub const TAB_BAR_FROM_Y: f32 = 900.0;

/// A pane's flags byte: bit 0x20, its owner is one more step away.
pub const PANE_FLAGS: Field<u8> = Field::new(65);
/// ... the bit.
pub const PANE_FLAG_INDIRECT: u8 = 0x20;
/// A pane's owner (or, with the flag, the owner's holder: its +48).
pub const PANE_OWNER: u64 = 32;
/// ... the holder's owner.
pub const PANE_OWNER_INDIRECT: u64 = 48;
/// A pane's name (a pointer to its text).
pub const PANE_NAME: Field<u64> = Field::new(0x18);
/// The owner's screen (for the trace).
pub const OWNER_SCREEN: Field<u64> = Field::new(40);
/// A page object's name, f_807923a0's: +128, then +248, then +24, its text.
pub const PAGE_NAME_WALK: [u64; 3] = [128, 248, 24];
/// A button's focus state (0: not focused).
pub const BUTTON_STATE: Field<u8> = Field::new(56);
/// A button's boxes (0xb0 apart): the first is its hit box.
pub const BUTTON_BOX: Field<u64> = Field::new(0x58);
/// A box's global matrix, 3 x 4 by column (the translation at +0x4c, +0x50; the layout's units).
pub const BOX_MATRIX: u64 = 0x28;
/// ... its rectangle (x, y, w, h about the box's origin).
pub const BOX_RECT: u64 = 0x84;
/// ... its layout (a pause menu slot's own: `PaItemMenuBtn_00`, `PaEquipmentBtn_00` ...).
pub const BOX_LAYOUT: Field<u64> = Field::new(0x18);
/// A layout's panes, 0xb0 bytes each in its order: the first is its root pane (a slot's: at the slot's centre).
pub const LAYOUT_PANES: Field<u64> = Field::new(0x100);
/// A layout's file resource (the UIL header).
pub const LAYOUT_RES: Field<u64> = Field::new(0xf8);
/// The resource's layout name (a guest string).
pub const RES_NAME: Field<u64> = Field::new(0x18);
/// The resource's pane names: one string pointer a pane, in the panes' order.
pub const RES_PANE_NAMES: Field<u64> = Field::new(0x20);
/// A layout's pane count (its low 16 bits).
pub const LAYOUT_COUNT: Field<u16> = Field::new(0x13c);
/// One pane's size in the array.
pub const PANE_SIZE: u64 = 0xb0;
/// A pane's layout.
pub const PANE_LAYOUT: Field<u64> = Field::new(0x18);
/// The translation across.
pub const PANE_X: Field<f32> = Field::new(0x4c);
/// The translation up.
pub const PANE_Y: Field<f32> = Field::new(0x50);

// ---- the overlays' prompts (their button guides: a key icon and a label, bottom right)

/// The system screens' overlay (`SystemOverlay_00`: Save, Load, Options ...).
#[must_use]
pub fn system_overlay_vtable() -> u64 {
    Location::saves_overlayVtable.addr()
}
/// ... its guides shown (i32) and its guide panes (a pointer to them).
pub const SYSTEM_OVERLAY_GUIDES: (u64, u64) = (0x2b8, 0x2c0);
/// The pause menu's overlay (`MenuOverlay_00`).
#[must_use]
pub fn pause_overlay_vtable() -> u64 {
    Location::saves_pauseOverlayVtable.addr()
}
/// The pause menu's body (`PlusMenu_00`).
#[must_use]
pub fn pause_body_vtable() -> u64 {
    pause_screen_vtable()
}
/// The screen canvas's two 4x4 projection matrices, the second flipping the Y axis.
pub const SCREEN_PROJECTION: u64 = 0x1b8 + 8;
/// The embedded pane table of the screen's layout (`MenuOverlay_00` for the header, `PlusMenu_00` for the body).
pub const OVERLAY_TABLE: Field<u64> = Field::new(0x80);
/// The table's resource.
pub const OVERLAY_RESOURCE: Field<u64> = Field::new(0xf8);
/// The table's live pane array.
pub const OVERLAY_PANES: Field<u64> = Field::new(0x100);
/// The number of panes in that array, in resource order.
pub const OVERLAY_PANE_COUNT: Field<u16> = Field::new(0x13c);
/// The resource's layout name.
pub const OVERLAY_NAME: Field<u64> = Field::new(0x18);
/// The resource's pane names, one pointer per pane in the table.
pub const OVERLAY_PANE_NAMES: Field<u64> = Field::new(0x20);
/// The stride of the live pane array.
pub const OVERLAY_PANE_SIZE: u64 = 0xb0;
/// A pane's local X, before its transform and those of its parents.
pub const OVERLAY_LOCAL_X: Field<f32> = Field::new(0x6c);
/// A pane's local Y, before its transform and those of its parents.
pub const OVERLAY_LOCAL_Y: Field<f32> = Field::new(0x70);
/// A pane's opacity before its parents' fades are applied.
pub const OVERLAY_LOCAL_ALPHA: Field<f32> = Field::new(0x74);
/// The X scale in the pane's global matrix.
pub const OVERLAY_WORLD_SCALE_X: Field<f32> = Field::new(0x28);
/// The Y scale in the pane's global matrix.
pub const OVERLAY_WORLD_SCALE_Y: Field<f32> = Field::new(0x38);
/// The X translation in the pane's global matrix.
pub const OVERLAY_WORLD_X: Field<f32> = Field::new(0x4c);
/// The Y translation in the pane's global matrix.
pub const OVERLAY_WORLD_Y: Field<f32> = Field::new(0x50);
/// The first word of the live pane holds its dirty flags.
pub const OVERLAY_DIRTY: Field<u32> = Field::new(0);
/// The dirty bit that causes the transform and its children's to be updated.
pub const OVERLAY_DIRTY_TRANSFORM: u32 = 0x40;
/// The dirty bit that causes inherited opacity to be recalculated.
pub const OVERLAY_DIRTY_ALPHA: u32 = 1 << 5;
/// The live pane's flags byte. Bit 0 allows the native draw walker to visit it.
pub const OVERLAY_VISIBILITY: Field<u8> = Field::new(0xa8);
/// ... its guides made (i32) and its guide panes.
pub const PAUSE_OVERLAY_GUIDES: (u64, u64) = (0x338, 0x340);
/// A pane's flags (bit 0: shown) and its alpha as drawn.
pub const GUIDE_PANE_FLAGS: u64 = 0xa8;
/// ... its alpha as drawn (its parents' too).
pub const GUIDE_PANE_ALPHA: u64 = 0x78;
/// The sites' registers: the overlay, the guide, its key (the guide fill's x0, w1, w2).
pub const GUIDE_SET_REGS: (usize, usize, usize) = (0, 1, 2);
/// The second box's scale.
pub const BOX2_SCALE: u64 = 0xd8;
/// The second box's translation (centred on the slot's picture).
pub const BOX2_CENTRE: u64 = 0xfc;

// ---- Key Items' items ----

/// The item database's holder.
#[must_use]
pub fn item_db_slot() -> u64 {
    Location::items_pouch.addr()
}
/// An item list: its count.
pub const ITEM_LIST_COUNT: Field<i32> = Field::new(8);
/// ... its entries.
pub const ITEM_LIST_ENTRIES: Field<u64> = Field::new(16);
/// The two lists of the database Key Items' page shows, in its order.
pub const ITEM_LISTS: [u64; 2] = [4, 3];

// ---- the game's functions ----

/// The one game build the pause overlay's directional cue was read on. Its sound event has no counterpart
/// found that a device has confirmed for another build, so its caller asks which build it is on instead of
/// calling blind (the tracker's 113-24).
pub const TAB_SOUND_BUILD: &str = "e0f3ccfa";

/// The focus setter (screen, button, flag), as the game's screens call it. (0: this build names none, and the callers refuse.)
pub fn focus_set() -> GameFn {
    GameFn(crate::locations::Location::menu_focusSet.addr())
}

/// The item database's list (db, which). (0: this build names none, and the callers refuse.)
pub fn item_list() -> GameFn {
    GameFn(crate::locations::Location::menu_itemList.addr())
}

/// An entry's key, step one. (0: this build names none, and the callers refuse.)
pub fn item_key_a() -> GameFn {
    GameFn(crate::locations::Location::menu_itemKeyA.addr())
}

/// ... step two (its second argument 0). (0: this build names none, and the callers refuse.)
pub fn item_key_b() -> GameFn {
    GameFn(crate::locations::Location::menu_itemKeyB.addr())
}

/// ... step three: a string, its text first. (0: this build names none, and the callers refuse.)
pub fn item_key_c() -> GameFn {
    GameFn(crate::locations::Location::menu_itemKeyC.addr())
}

/// An entry's pane's name (its text first). (0: this build names none, and the callers refuse.)
pub fn item_pane_name() -> GameFn {
    GameFn(crate::locations::Location::menu_itemPaneName.addr())
}

/// The pane of a name in a layout. (0: this build names none, and the callers refuse.)
pub fn layout_pane() -> GameFn {
    GameFn(crate::locations::Location::menu_layoutPane.addr())
}

/// A pane's position: x in s0, y in s1. (0: this build names none, and the callers refuse.)
pub fn pane_pos() -> GameFn {
    GameFn(crate::locations::Location::menu_panePos.addr())
}

/// Key Items' refresh (screen, its key buffer): the cursor's key and the item's name and description. (0: this build names none, and the callers refuse.)
pub fn item_refresh() -> GameFn {
    GameFn(crate::locations::Location::menu_itemRefresh.addr())
}

/// The menu functions of a fake build, named in the table the way a real build's table names its own. Tests only: a
/// test that drives the mouse, an item lookup or Key Items names them here and then registers what they answer.
#[cfg(test)]
pub fn fake_functions() {
    for (at, f) in [
        (crate::locations::Location::menu_focusSet, FAKE_FOCUS_SET),
        (crate::locations::Location::menu_itemList, FAKE_ITEM_LIST),
        (crate::locations::Location::menu_itemKeyA, FAKE_ITEM_KEY_A),
        (crate::locations::Location::menu_itemKeyB, FAKE_ITEM_KEY_B),
        (crate::locations::Location::menu_itemKeyC, FAKE_ITEM_KEY_C),
        (crate::locations::Location::menu_itemPaneName, FAKE_ITEM_PANE_NAME),
        (crate::locations::Location::menu_layoutPane, FAKE_LAYOUT_PANE),
        (crate::locations::Location::menu_panePos, FAKE_PANE_POS),
        (crate::locations::Location::menu_itemRefresh, FAKE_ITEM_REFRESH),
    ] {
        crate::locations::fake::set(at, f);
    }
}

/// Where a fake build's focus setter stands.
#[cfg(test)]
pub const FAKE_FOCUS_SET: u64 = 0x9e00_1000;
/// Where a fake build's item-database list stands.
#[cfg(test)]
pub const FAKE_ITEM_LIST: u64 = 0x9e00_1010;
/// Where a fake build's key step one stands.
#[cfg(test)]
pub const FAKE_ITEM_KEY_A: u64 = 0x9e00_1020;
/// Where a fake build's key step two stands.
#[cfg(test)]
pub const FAKE_ITEM_KEY_B: u64 = 0x9e00_1030;
/// Where a fake build's key step three stands.
#[cfg(test)]
pub const FAKE_ITEM_KEY_C: u64 = 0x9e00_1040;
/// Where a fake build's pane name stands.
#[cfg(test)]
pub const FAKE_ITEM_PANE_NAME: u64 = 0x9e00_1050;
/// Where a fake build's pane-by-name lookup stands.
#[cfg(test)]
pub const FAKE_LAYOUT_PANE: u64 = 0x9e00_1060;
/// Where a fake build's pane position stands.
#[cfg(test)]
pub const FAKE_PANE_POS: u64 = 0x9e00_1070;
/// Where a fake build's Key Items refresh stands.
#[cfg(test)]
pub const FAKE_ITEM_REFRESH: u64 = 0x9e00_1080;

// ---- the sites ----

/// menu.focus (entry): the screen.
pub const FOCUS_SCREEN_REG: usize = 0;
/// ... the pane.
pub const FOCUS_PANE_REG: usize = 1;
/// menu.update (entry): the screen.
pub const UPDATE_SCREEN_REG: usize = 0;
/// pausePages.turn: the pause screen whose category is being changed.
pub const TURN_SCREEN_REG: usize = 0;
/// ... the native category the turn leaves.
pub const TURN_FROM_REG: usize = 1;
/// ... the category being set.
pub const TURN_TARGET_REG: usize = 2;

/// MapMenu_00 in its small form during play, shared with the full pause map.
pub mod minimap {
    use crate::mem::Field;

    /// Screen manager index.
    pub const INDEX: Field<u64> = Field::new(0x48);
    /// A pending open (positive) or close (negative).
    pub const REQUEST: Field<i8> = Field::new(0x1a5);
    /// Closed, opening, open or closing.
    pub const STATE: Field<u8> = Field::new(0x1a6);
    /// Whether the screen draws.
    pub const VISIBLE: Field<u8> = Field::new(0x1a8);
    /// Small form when set.
    pub const MINI: Field<u8> = Field::new(0x2350);
    /// Direct opening flag.
    pub const DIRECT: Field<u8> = Field::new(0x2354);
    /// Open and close entries on the screen class.
    pub const OPEN: Field<u64> = Field::new(0x28);
    /// Close entry on the screen class.
    pub const CLOSE: Field<u64> = Field::new(0x30);
}
