//! The pause pages in navigation order and the native parts that draw them.

use core::cmp::Ordering;

mod canvas;
pub use canvas::{Canvas, set_menu_projection};
pub(in crate::menus) mod carousel;
pub(in crate::menus) mod footer;
pub(in crate::menus) mod header;
pub(in crate::menus) mod navigation;
mod panes;
pub(in crate::menus) mod registered;
pub use footer::{FooterChrome, GuideText, footer_available, footer_chrome, footer_replaced, set_footer_extent};
pub use header::{
    OverlayState, TabPreview, header_y, mark_header_draw, overlay_state, overlay_visible, tab_highlight_scale,
    tab_previews, template_visible,
};
pub use registered::inspector;
pub use registered::panel_page_shown;
#[cfg(feature = "fake")]
pub use registered::testing;
pub use registered::{
    FooterAction, FooterActionError, FooterChange, HostedPage, PagePlacement, PagePress, activate_footer_action,
    active_page, active_visit, add_footer_action, add_page, change_footer_action, controller_back, cover_input,
    custom_controls_active, filter_buttons, footer_action_available, hosted_page, owns_page, pages_available,
    pointer_back, remove_footer_action, remove_owner, remove_page, set_covered_actions, set_owner_grant,
    set_page_label, set_page_visible, show_custom_body, step_page, take_footer_presses, valid_page_id, wheel_turn,
};
mod strip;

/// Native transform and picture hooks shared by pause pages and Widescreen.
pub const RENDER_SITES: [&str; 5] =
    ["ui.paneNoParent", "ui.paneParent", "ui.panePlaced", "ui.pictureConstants", "ui.pictureDraw"];

/// Distance between page centres in the pause body's native layout units.
pub const PAGE_STRIDE: f32 = 4280.0;

/// One page's span of the shared pause backdrop, when the carousel crops it.
#[derive(Clone, Copy)]
pub struct BackdropPage {
    /// The page's original centre on the backdrop strip, in layout units.
    pub centre: f32,
    /// Its displacement on the strip for this turn.
    pub shift: f32,
}

/// Match a native pause tab pane used for a mod page.
pub fn is_reusable_tab(matches: impl Fn(&str) -> bool) -> bool {
    crate::pause_buttons::layout::TAB_NAMES.iter().any(|name| matches(name))
}

/// Whether the shared pause backdrop needs clipping to the page being drawn.
#[must_use]
pub fn backdrop_clip_active() -> bool {
    carousel::backdrop_clip_active()
}

/// The shared backdrop's centre and its visible page spans when the carousel crops it.
#[must_use]
pub fn backdrop_page(pane: u64) -> Option<(f32, BackdropPage)> {
    carousel::backdrop_page(pane)
}

/// The additional displacement for a native paper or body moving with a mod page turn, or for a tab of the strip that the
/// game's opening animation moved.
/// Apply it after the widescreen planner has placed the pane. `extra` is the menu's added half-width.
#[must_use]
pub fn page_slide_offset(pane: u64, extra: f32) -> Option<f32> {
    carousel::page_slide_offset(pane, extra).or_else(|| header::caption_offset(pane))
}

/// Whether the registered strip places its own captions and draws the shared highlight.
#[must_use]
pub fn tab_highlights_active() -> bool {
    header::highlights_active()
}

/// A stock page's identity, independent of its position in the header.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PageId {
    /// Collection.
    Collection,
    /// Equipment.
    Equipment,
    /// Items.
    Items,
    /// System.
    System,
}

/// A stock slot group and the bounds of its drawn frame about the slot's native origin.
/// Slots outside the list use the native hit box from their own layout.
type SlotFrames = &'static [(&'static [&'static str], [i16; 4])];

/// How the widescreen layout treats a page's own panes.
#[derive(Clone, Copy)]
pub enum PanePlacement {
    /// Let the native layout place the pane.
    Native,
    /// Anchor to the left side.
    Left,
    /// Anchor to the right side.
    Right,
    /// Extend the pane to match the available width.
    Grow,
    /// Keep a capture or control sheet whole.
    Keep,
}

/// A stock page and its native parts.
pub struct StockPage {
    /// The page's identity.
    pub id: PageId,
    /// The native page's layout name, also used to identify the owner of its buttons.
    pub layout: &'static str,
    /// The game's pause sequence category for this page.
    native_category: u32,
    /// The page's content part in `PlusMenu_00`.
    body_pane: &'static str,
    /// The page's other panes in `PlusMenu_00`, outside its content part.
    body_decoration: &'static [(&'static str, PanePlacement)],
    /// Overlay pictures driven by the native 3D preview transitions. Their capture panes stay native.
    native_effects: &'static [(&'static str, PanePlacement)],
    /// This page paints from the shared backdrop strip.
    strip_art: bool,
    /// Whether this page should be laid out on a single canvas when widened.
    pub own_canvas: bool,
    content_placement: &'static [(PanePlacement, &'static [&'static str])],
    /// The page's caption part in `MenuOverlay_00`.
    pub tab_pane: &'static str,
    /// Layout units from the native pane's origin to either edge of its tab cell.
    tab: strip::Cell,
    slot_frames: SlotFrames,
    model_drag: Option<[f32; 4]>,
}

impl StockPage {
    /// The placement of a decoration or preview overlay this page owns in the outer pause layout.
    pub fn outer_placement(&self, is_pane: impl Fn(&str) -> bool) -> Option<PanePlacement> {
        self.body_decoration
            .iter()
            .chain(self.native_effects)
            .find_map(|&(name, placement)| is_pane(name).then_some(placement))
    }

    /// The placement override for a pane inside this page's content layout.
    pub fn content_placement(&self, is_pane: impl Fn(&str) -> bool) -> Option<PanePlacement> {
        self.content_placement
            .iter()
            .find_map(|&(placement, names)| names.iter().any(|name| is_pane(name)).then_some(placement))
    }

    pub(super) fn slot_frame(&self, name: &str) -> Option<[i16; 4]> {
        self.slot_frames.iter().find_map(|&(names, bounds)| names.contains(&name).then_some(bounds))
    }

    pub(super) fn has_model_drag(&self) -> bool {
        self.model_drag.is_some()
    }

    pub(super) fn drags_model(&self, x: f32, y: f32) -> bool {
        self.model_drag.is_some_and(|[left, right, bottom, top]| x > left && x < right && y > bottom && y < top)
    }
}

use PanePlacement::{Grow, Keep, Left, Native, Right};

/// The pause menu's stock pages from left to right, as the game steps through them.
pub const STOCK_PAGES: &[StockPage] = &[
    StockPage {
        id: PageId::Collection,
        layout: "PaCollectMenu_00",
        native_category: 0,
        body_pane: "Pa_Collect_00",
        body_decoration: &[("P_InfoBg_00", Grow)],
        native_effects: &[("P_3DFade_01", Keep)],
        strip_art: true,
        own_canvas: false,
        content_placement: &[(Right, &["N_ItemAll_00", "N_Arrow_00"])],
        tab_pane: "Pa_Category_00",
        tab: strip::Cell::new(227.0, 230.0),
        slot_frames: &[
            (&["Pa_Bag_00", "Pa_Bag_01", "Pa_Bag_02", "Pa_Bag_03", "Pa_Bag_04", "Pa_Bag_05"], [-116, 116, -122, 114]),
            (&["Pa_Fairy_00", "Pa_Fairy_01", "Pa_Fairy_02"], [-230, 230, -154, 156]),
            (&["Pa_Gauntlet_00", "Pa_Scales_00"], [-166, 166, -168, 168]),
            (&["Pa_Gauntlet_01"], [-162, 170, -250, 230]),
            (&["Pa_HeartPiece_00"], [-252, 248, -240, 214]),
            (&["Pa_Membership_00"], [-166, 166, -178, 172]),
            (&["Pa_Ocarina_00", "Pa_Ocarina_01"], [-284, 286, -202, 204]),
            (&["Pa_SkullSign_00"], [-216, 214, -222, 230]),
        ],
        model_drag: None,
    },
    StockPage {
        id: PageId::Equipment,
        layout: "PaEquipmentMenu_00",
        native_category: 3,
        body_pane: "Pa_Equip_00",
        body_decoration: &[("P_InfoBg_01", Grow), ("P_MenuBgAmiibo_00", Left), ("N_Pos_00", Native)],
        native_effects: &[("P_Equipment3DFade_00", Native)],
        strip_art: true,
        own_canvas: false,
        content_placement: &[
            (
                Left,
                &[
                    "Pa_HeadEquip_00",
                    "Pa_HeadEquip_01",
                    "Pa_HeadEquip_02",
                    "Pa_HeadEquip_03",
                    "Pa_FootEquip_00",
                    "Pa_FootEquip_01",
                    "P_AmiiboIcon_00",
                    "N_Arrow_00",
                ],
            ),
            (
                Right,
                &[
                    "Pa_Epuipment_00",
                    "Pa_Epuipment_01",
                    "Pa_Epuipment_02",
                    "Pa_Epuipment_03",
                    "Pa_Epuipment_04",
                    "Pa_Epuipment_05",
                    "Pa_Epuipment_06",
                    "Pa_Epuipment_07",
                    "Pa_Epuipment_08",
                    "N_Arrow_01",
                ],
            ),
        ],
        tab_pane: "Pa_Category_01",
        tab: strip::Cell::new(230.0, 230.0),
        slot_frames: &[
            (&["Pa_Epuipment_00", "Pa_Epuipment_01", "Pa_Epuipment_02"], [-130, 130, -266, 266]),
            (&["Pa_Epuipment_03", "Pa_Epuipment_04", "Pa_Epuipment_05"], [-160, 160, -226, 232]),
            (&["Pa_Epuipment_06", "Pa_Epuipment_07", "Pa_Epuipment_08"], [-170, 170, -196, 192]),
            (&["Pa_FootEquip_00", "Pa_FootEquip_01", "Pa_HeadEquip_01", "Pa_HeadEquip_02"], [-172, 172, -192, 192]),
            (&["Pa_HeadEquip_00"], [-154, 154, -134, 134]),
        ],
        model_drag: None,
    },
    StockPage {
        id: PageId::Items,
        layout: "PaItemMenu_00",
        native_category: 4,
        body_pane: "Pa_Item_00",
        body_decoration: &[
            ("P_InfoBg_02", Grow),
            ("P_InfoBg_03", Right),
            ("P_MenuBgArrow_00", Left),
            ("N_Pos_01", Native),
        ],
        native_effects: &[("P_3DFade_02", Keep)],
        strip_art: true,
        own_canvas: false,
        content_placement: &[(Left, &["N_ItemAll_00", "N_Arrow_00"])],
        tab_pane: "Pa_Category_02",
        tab: strip::Cell::new(230.0, 230.0),
        slot_frames: &[
            (&["Pa_ItemIcon_00"], [-126, 122, -236, 236]),
            (&["Pa_ItemIcon_01"], [-144, 146, -158, 158]),
            (&["Pa_ItemIcon_02"], [-138, 134, -178, 178]),
            (
                &[
                    "Pa_ItemIcon_04",
                    "Pa_ItemIcon_05",
                    "Pa_ItemIcon_17",
                    "Pa_ItemIcon_18",
                    "Pa_ItemIcon_19",
                    "Pa_ItemIcon_20",
                    "Pa_ItemIcon_21",
                ],
                [-134, 134, -124, 124],
            ),
            (&["Pa_ItemIcon_06"], [-234, 234, -432, 192]),
            (&["Pa_ItemIcon_07"], [-198, 202, -168, 168]),
            (&["Pa_ItemIcon_08"], [-226, 226, -228, 226]),
            (&["Pa_ItemIcon_09", "Pa_ItemIcon_10", "Pa_ItemIcon_11"], [-228, 224, -70, 70]),
            (&["Pa_ItemIcon_12"], [-142, 142, -100, 100]),
            (&["Pa_ItemIcon_14", "Pa_ItemIcon_15", "Pa_ItemIcon_16"], [-148, 148, -170, 170]),
            (&["Pa_ItemIcon_03", "Pa_ItemIcon_22"], [-136, 136, -106, 106]),
            (&["Pa_ItemIcon_23"], [-120, 120, -126, 126]),
            (&["Pa_ItemIcon_24"], [-118, 118, -120, 120]),
        ],
        model_drag: Some([300.0, 1900.0, -900.0, 880.0]),
    },
    StockPage {
        id: PageId::System,
        layout: "PaSystemMenu_00",
        native_category: 5,
        body_pane: "Pa_System_00",
        body_decoration: &[("P_SystemBg_00", Left)],
        native_effects: &[],
        strip_art: false,
        own_canvas: true,
        content_placement: &[(Keep, &["Pa_SystemController_00"])],
        tab_pane: "Pa_Category_03",
        tab: strip::Cell::new(230.0, 228.0),
        slot_frames: &[(
            &[
                "Pa_Button_00",
                "Pa_Button_01",
                "Pa_Button_02",
                "Pa_Button_03",
                "Pa_Button_04",
                "Pa_Button_05",
                "Pa_Button_06",
            ],
            [-344, 344, -84, 86],
        )],
        model_drag: None,
    },
];

pub(super) fn by_layout(name: &str) -> Option<&'static StockPage> {
    STOCK_PAGES.iter().find(|page| page.layout == name)
}

pub(super) fn stock_page(id: PageId) -> &'static StockPage {
    &STOCK_PAGES[index(id)]
}

pub(super) fn index(id: PageId) -> usize {
    STOCK_PAGES.iter().position(|page| page.id == id).expect("stock page registered")
}

/// Compares a requested page to the current page in native navigation order.
pub(super) fn direction(current: PageId, target: PageId) -> Ordering {
    index(target).cmp(&index(current))
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(super) enum Tab {
    Left,
    Page(PageId),
    Custom(u64),
    Right,
}

impl From<strip::Hit> for Tab {
    fn from(hit: strip::Hit) -> Self {
        match hit {
            strip::Hit::Left => Self::Left,
            strip::Hit::Tab(i) => Self::Page(STOCK_PAGES[i].id),
            strip::Hit::Right => Self::Right,
        }
    }
}

/// The Minus menu's panel's Map is the map screen's (`MapMenu_00`, the HUD's minimap otherwise): hidden whole while a
/// mod page shows over it, shown again after (the game hides it itself where it should not show). The root it hid is
/// remembered: a layout replaced meanwhile has its own root hidden, and the old one's visibility is not put on it.
pub(in crate::menus) fn panel_map(screen: u64) {
    // (0: the game's; else hidden by the panel, 1 when it was shown before, 2 when the game had it hidden; and the root.
    //  The HUD's update and the overlay's both come here, each on a thread of the game's)
    static HIDDEN: std::sync::Mutex<(u8, u64)> = std::sync::Mutex::new((0, 0));
    let mut held = HIDDEN.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let hide = panel_page_shown();
    let (hidden, hidden_root) = *held;
    if !hide && hidden == 0 {
        return;
    }
    let root = crate::layout::menus::SCREEN_LAYOUT
        .read_ptr(screen)
        .and_then(|layout| crate::layout::menus::OVERLAY_TABLE.read_ptr(layout))
        .and_then(|table| panes::PaneTable::read(table, "MapMenu_00"))
        .and_then(|layout| layout.pane("RootPane"));
    if hide {
        let Some(root) = root else { return };
        let shown = crate::layout::menus::OVERLAY_VISIBILITY.read(root).is_some_and(|flags| flags & 1 != 0);
        // (hidden already; the game can show it once more, opening on its Map after the page has come)
        if hidden != 0 && hidden_root == root && !shown {
            return;
        }
        panes::set_visible(root, false);
        *held = (if shown { 1 } else { 2 }, root);
    } else {
        if hidden == 1
            && let Some(root) = root.filter(|&root| hidden_root == root)
        {
            panes::set_visible(root, true);
        }
        *held = (0, 0);
    }
}
