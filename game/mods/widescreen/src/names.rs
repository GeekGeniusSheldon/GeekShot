//! The layouts and panes the planner treats by name, as the ultrawide UI romfs mod's `rules.py` and `menu.py` do by
//! hand (`host/hos_wide_ui.c`'s lists, `RULES` and `classify`).
//!
//! A pane is classed once, when it is first placed in a layout (and again after a change of the screen's shape): its
//! layout's kind, its own rule, and what the HUD's groups and the map need of it ([`Class`]). The map screen's
//! layout and panes are `game_core::layout::map`'s.

use game_core::layout::map::{self as lm, panes as lmp};

use game_core::menus::pause_pages::{PanePlacement, STOCK_PAGES};

#[cfg(test)]
use game_core::menus::pause_pages::PageId;

/// How a layout is placed.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum LayoutKind {
    /// By the plan.
    #[default]
    Plain,
    /// By code from the world (a 3D gauge, a pointer, a speech bubble): never moved.
    World,
    /// On a screen kept whole: its canvas already spans the screen.
    Whole,
    /// Held where the game puts it, at the HUD's size (the text box and its choices).
    Held,
    /// A pause menu page: by hand.
    Page,
    /// A page with a canvas of its own (the System page).
    Canvas,
}

/// The canvas's edge a [`Rule::Squeeze`] pane is held at on a narrower picture.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Edge {
    /// The top (the header).
    Top,
    /// The bottom (the prompt bar).
    Bottom,
}

/// What the plan does with one pane, by its name.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Rule {
    /// As the plan finds it.
    #[default]
    None,
    /// Kept where it is.
    Keep,
    /// Kept, but what is in it is looked into.
    KeepLook,
    /// Drawn the screen's width.
    Widen,
    /// Moved to the left side.
    Left,
    /// Moved to the right side.
    Right,
    /// Slid in by the game from beside its parent: planned where it comes to rest.
    Slide,
    /// At the canvas's origin it tells the map page (kept over the map there); on the minimap it moves with it.
    KeepOrigin,
    /// A held layout's group at its canvas's right edge: in to the screen's side where that is inside the canvas.
    HeldRight,
    /// Kept, at the menus' width (a carousel cut off at its own width).
    KeepWide,
    /// Grown by the screen's extra width (the item preview's panels).
    Grow,
    /// A tab of the menus' header, or its L or R sign: at the menus' width factor times its place across, the tab bar
    /// spread over the header as it reaches the picture's edges (Extended).
    Spread,
    /// A tab's highlight: drawn as much wider as its tab's place is spread ([`Rule::Spread`]).
    SpreadWide,
    /// A Plus-menu highlight whose width comes from the tab layout when mod tabs are present.
    PauseHighlight,
    /// Kept beside the map on the map page.
    KeepTab,
    /// In a layout drawn over the whole picture while the menus are in the middle 16:9 (the system overlay, kept whole
    /// for the item wheel's background): drawn at its own shape in the middle 16:9, its across axis and its place
    /// across times the middle's share of the width (the overlay's header and its prompt bar). On a narrower picture,
    /// at its own shape at the picture's width, held at the canvas's edge it names (#4078).
    Squeeze(Edge),
    /// A strip of pause menu pages.
    Strip,
    /// A pane in a strip whose children are its pages' too.
    Pages,
    /// The pages' background, drawn in pieces.
    Split,
    /// A quarter of the area title card's large frame (or its shadow) on the left: on a wider screen drawn in three
    /// strips that reach the picture's side ([`crate::title`]), on a narrower one drawn the screen's width.
    TitleFrameLeft,
    /// ... on the right.
    TitleFrameRight,
}

/// One of the HUD's groups the Custom placement moves.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Group {
    /// The hearts and magic.
    Health,
    /// The equipped items.
    Items,
    /// The action prompts.
    Action,
}

impl Group {
    /// Every group.
    pub const ALL: [Group; 3] = [Group::Health, Group::Items, Group::Action];

    /// Its index.
    #[must_use]
    pub fn index(self) -> usize {
        self as usize
    }
}

/// What a pane is to the plan.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Class {
    /// Its layout's kind.
    pub lkind: LayoutKind,
    /// Its own rule.
    pub rule: Rule,
    /// Its layout is one of the HUD's.
    pub hud: bool,
    /// Its layout is drawn over the whole picture, never made smaller.
    pub whole: bool,
    /// Its layout is the system overlay's.
    pub overlay: bool,
    /// Its layout is `MapMenu_00` (the minimap and the map page).
    pub map_layout: bool,
    /// Its layout is the loading fade's.
    pub fade: bool,
    /// Its layout is the action prompts'.
    pub action_layout: bool,
    /// The custom placement's group it heads.
    pub custom_group: Option<Group>,
    /// It heads the minimap's visible group (the map, its markers and frame).
    pub minimap_group: bool,
    /// It is the dungeon's map on the map page: made as a root of its own but drawn in the page's root pane, whose fit
    /// it takes there.
    pub fitted_inside: bool,
    /// Its layout's root is not fitted on a narrower screen (`UNFITTED_LAYOUTS`).
    pub unfitted: bool,
}

/// The names a pane is classed by: its layout's and its own.
pub trait Names {
    /// Whether its layout's name is `name`.
    fn layout_is(&self, name: &str) -> bool;
    /// Whether its own name is `name`.
    fn pane_is(&self, name: &str) -> bool;
}

/// Names as text (`None`: none read).
#[derive(Debug, Clone, Copy, Default)]
pub struct TextNames<'a> {
    /// The layout's name.
    pub layout: Option<&'a str>,
    /// The pane's name.
    pub pane: Option<&'a str>,
}

impl Names for TextNames<'_> {
    fn layout_is(&self, name: &str) -> bool {
        self.layout == Some(name)
    }
    fn pane_is(&self, name: &str) -> bool {
        self.pane == Some(name)
    }
}

/// Layouts placed by code from the world.
pub const WORLD_LAYOUTS: [&str; 3] = ["PlayerStatus3D_00", "Pointer_00", "BalloonMessage_00"];
/// Layouts of screens kept whole (the item wheel's background, the event fade): nothing in them moves or widens (the
/// item wheel's background widened to 5160 units mapped its capture over 3840 / 5160 of the screen).
pub const WHOLE_LAYOUTS: [&str; 2] = ["ShortCutBG_00", "EventFade_00"];
/// Layouts held where the game puts them, at the HUD's size: the text box and its choices (fitted as a menu's, the
/// choices came out at another scale than the box).
pub const HELD_LAYOUTS: [&str; 1] = ["MessageDialog_00"];
/// The HUD's root layouts: the hearts, magic, rupees and buttons; the place's name; the minimap (the map page is the
/// same layout); the text box's button guide; and the ones placed from the world.
pub const HUD_LAYOUTS: [&str; 8] = [
    "PlayerStatus_00",
    "Location_00",
    lm::MAP_LAYOUT,
    "Talk_00",
    "MessageLog_01",
    "PlayerStatus3D_00",
    "Pointer_00",
    "BalloonMessage_00",
];
/// Layouts kept the size of a picture over the whole screen: the loading fade.
pub const FULL_LAYOUTS: [&str; 1] = ["LoadingFade_00"];
/// Layouts whose root is not fitted on a narrower screen: the Game Over, whose text and fire are captures the game
/// takes at its own place and draws back at the root's (fitted, each capture drew them smaller again, the fire off the
/// text, Longshot #4078). It is drawn at the game's size instead: its title and buttons stay inside the width, only its
/// blurred backdrop at the canvas's edges runs past the sides.
pub const UNFITTED_LAYOUTS: [&str; 1] = ["GameOver_00"];

/// The panes treated by name: layout, pane, rule.
pub const RULES: &[(&str, &str, Rule)] = &[
    // (the system overlay, kept whole: its header and its prompts as the menus are, not stretched)
    ("SystemOverlay_00", "N_Header_00", Rule::Squeeze(Edge::Top)),
    ("SystemOverlay_00", "N_Footer_00", Rule::Squeeze(Edge::Bottom)),
    // (the HUD: the left gauges are moved by name, their group stays where the pause menu places part of it)
    ("PlayerStatus_00", "N_ScaleL_00", Rule::KeepLook),
    ("PlayerStatus_00", "N_ScaleL_01", Rule::KeepLook),
    ("PlayerStatus_00", "Pa_HeartGauge_00", Rule::Left),
    ("PlayerStatus_00", "Pa_MpGauge_00", Rule::Left),
    ("PlayerStatus_00", "Pa_AgonyStone_00", Rule::Left),
    // (the pause menu: the page strips and the item preview's panels by hand. The game view's fades while a page
    // changes, a capture each and the picture drawing it, kept at their size)
    ("PlusMenu_00", "N_MenuChange_00", Rule::Strip),
    ("PlusMenu_00", "N_MenuChange_01", Rule::Strip),
    ("PlusMenu_00", "N_DreamInfo_00", Rule::Pages),
    ("PlusMenu_00", "P_MenuBg_00", Rule::Split),
    ("PlusMenu_00", "N_3DFade_00", Rule::Keep),
    ("PlusMenu_00", "C_3DFade_00", Rule::Keep),
    ("PlusMenu_00", "C_3DFade_01", Rule::Keep),
    // (the menus' header: the L and R signs spread along with the registered tabs, each highlight as much wider)
    ("MenuOverlay_00", "T_BtnL_00", Rule::Spread),
    ("MenuOverlay_00", "T_BtnR_00", Rule::Spread),
    // Both layers follow Back even when a wrapped footer spans the original canvas.
    ("MenuOverlay_00", "W_GuideBg_00", Rule::Right),
    ("MenuOverlay_00", "W_GuideBg_01", Rule::Right),
    ("PaMenuCategory_00", "P_PlusMenuBg_00", Rule::PauseHighlight),
    ("PaMenuCategory_00", "P_MinusMenuBg_00", Rule::SpreadWide),
    // (the item quick select's carousel: its items scroll through the whole canvas, kept together)
    ("PaShortCutSlideList_00", "N_SlideList_00", Rule::KeepWide),
    // (an illustrated board, kept whole; a backdrop to the screen's width)
    ("ImportantMenu_01", "W_Window_00", Rule::Keep),
    ("ChallengeMenu_01", "P_TapestryMask_00", Rule::Widen),
    // (the Threads of Time and Map pages slide 20 to 80 units as they change: planned at rest)
    ("ChallengeMenu_01", "N_In_00", Rule::Slide),
    (lm::MAP_LAYOUT, lmp::MENU_IN, Rule::Slide),
    (lm::MAP_LAYOUT, lmp::IN_CHALLENGE, Rule::Slide),
    (lm::MAP_LAYOUT, lmp::TITLE, Rule::KeepTab),
    (lm::MAP_LAYOUT, lmp::PIC_FIELD, Rule::KeepTab),
    (lm::MAP_LAYOUT, lmp::FIELD, Rule::KeepTab),
    (lm::MAP_LAYOUT, lmp::GUIDE, Rule::KeepTab),
    // (the dungeon map page's floor list and its key, compass and map icons: beside the map, as the title is)
    (lm::MAP_LAYOUT, lmp::FLOOR_TABS, Rule::KeepTab),
    (lm::MAP_LAYOUT, lmp::ITEM_ICONS, Rule::KeepTab),
    // (the map's icons, placed by code over the map, and the world map: kept whole with the map under them. On the
    // minimap the icons' group moves out with it; at the canvas's origin it tells the map page)
    (lm::MAP_LAYOUT, lmp::ICONS, Rule::KeepOrigin),
    (lm::MAP_LAYOUT, lmp::ICONS_PART, Rule::Keep),
    (lm::MAP_LAYOUT, lmp::WORLD_MAP, Rule::Keep),
    ("Location_00", "P_DecoFrameLT_00", Rule::TitleFrameLeft),
    ("Location_00", "P_DecoFrameLTSh_00", Rule::TitleFrameLeft),
    ("Location_00", "P_DecoFrameRT_00", Rule::TitleFrameRight),
    ("Location_00", "P_DecoFrameRTSh_00", Rule::TitleFrameRight),
    ("Location_00", "P_DecoFrameLB_00", Rule::TitleFrameLeft),
    ("Location_00", "P_DecoFrameLBSh_00", Rule::TitleFrameLeft),
    ("Location_00", "P_DecoFrameRB_00", Rule::TitleFrameRight),
    ("Location_00", "P_DecoFrameRBSh_00", Rule::TitleFrameRight),
    // (the text box's choices: their column, at the canvas's right edge)
    ("MessageDialog_00", "N_BtnNum_00", Rule::HeldRight),
];

fn any(n: &impl Names, list: &[&str]) -> bool {
    list.iter().any(|l| n.layout_is(l))
}

impl Class {
    /// A pane's class from its layout's name and its own (`classify`).
    #[must_use]
    pub fn of(n: &impl Names) -> Class {
        let pause_page = STOCK_PAGES.iter().find(|page| n.layout_is(page.layout));
        let lkind = if any(n, &WORLD_LAYOUTS) {
            LayoutKind::World
        } else if let Some(page) = pause_page {
            if page.own_canvas { LayoutKind::Canvas } else { LayoutKind::Page }
        } else if any(n, &WHOLE_LAYOUTS) {
            LayoutKind::Whole
        } else if any(n, &HELD_LAYOUTS) {
            LayoutKind::Held
        } else {
            LayoutKind::Plain
        };
        let map_layout = n.layout_is(lm::MAP_LAYOUT);
        let action_layout = n.layout_is("DoCommand_00");
        let custom_group = if n.layout_is("PlayerStatus_00") {
            if n.pane_is("Pa_HeartGauge_00") || n.pane_is("Pa_MpGauge_00") {
                Some(Group::Health)
            } else if n.pane_is("Pa_SelectItem_00") {
                Some(Group::Items)
            } else {
                None
            }
        } else if action_layout && n.pane_is("N_PosType_00") {
            Some(Group::Action)
        } else {
            None
        };
        let placement = if n.layout_is("PlusMenu_00") {
            STOCK_PAGES.iter().find_map(|page| page.outer_placement(|name| n.pane_is(name)))
        } else {
            pause_page.and_then(|page| page.content_placement(|name| n.pane_is(name)))
        };
        let rule = if n.layout_is("MenuOverlay_00")
            && (STOCK_PAGES.iter().any(|page| n.pane_is(page.tab_pane))
                || game_core::menus::pause_pages::is_reusable_tab(|name| n.pane_is(name)))
        {
            Rule::Spread
        } else if let Some(placement) = placement {
            match placement {
                PanePlacement::Native => Rule::None,
                PanePlacement::Left => Rule::Left,
                PanePlacement::Right => Rule::Right,
                PanePlacement::Grow => Rule::Grow,
                PanePlacement::Keep => Rule::Keep,
            }
        } else {
            RULES
                .iter()
                .rev()
                .find(|(layout, pane, _)| n.layout_is(layout) && n.pane_is(pane))
                .map_or(Rule::None, |&(_, _, r)| r)
        };
        Class {
            lkind,
            rule,
            hud: any(n, &HUD_LAYOUTS),
            whole: lkind == LayoutKind::Whole || any(n, &FULL_LAYOUTS),
            overlay: n.layout_is("SystemOverlay_00"),
            map_layout,
            fade: n.layout_is("LoadingFade_00"),
            action_layout,
            custom_group,
            // (the visible map, its markers and frame, the visible map's scissor too; the capture roots are its
            // siblings)
            minimap_group: map_layout && (n.pane_is(lmp::IN_OUT) || n.pane_is(lmp::KEY_SMALL)),
            fitted_inside: map_layout && n.pane_is(lmp::DUNGEON_MAP),
            unfitted: any(n, &UNFITTED_LAYOUTS),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn of(layout: &str, pane: &str) -> Class {
        Class::of(&TextNames { layout: Some(layout), pane: Some(pane) })
    }

    #[test]
    fn the_hearts_are_the_huds_moved_left_in_the_health_group() {
        let c = of("PlayerStatus_00", "Pa_HeartGauge_00");
        assert!(c.hud);
        assert_eq!(c.lkind, LayoutKind::Plain);
        assert_eq!(c.rule, Rule::Left);
        assert_eq!(c.custom_group, Some(Group::Health));
        assert_eq!(of("PlayerStatus_00", "Pa_SelectItem_00").custom_group, Some(Group::Items));
        assert_eq!(of("DoCommand_00", "N_PosType_00").custom_group, Some(Group::Action));
        assert_eq!(of("DoCommand_00", "N_PosType_00").rule, Rule::None);
    }

    #[test]
    fn layouts_by_kind() {
        assert_eq!(of("Pointer_00", "x").lkind, LayoutKind::World);
        assert!(of("Pointer_00", "x").hud, "placed from the world, a HUD root still");
        assert_eq!(of("PaItemMenu_00", "x").lkind, LayoutKind::Page);
        assert_eq!(of("PaSystemMenu_00", "x").lkind, LayoutKind::Canvas);
        assert_eq!(of("EventFade_00", "x").lkind, LayoutKind::Whole);
        assert!(of("EventFade_00", "x").whole);
        assert!(of("LoadingFade_00", "x").whole && of("LoadingFade_00", "x").fade);
        assert_eq!(of("MessageDialog_00", "N_BtnNum_00").rule, Rule::HeldRight);
        assert_eq!(of("MessageDialog_00", "x").lkind, LayoutKind::Held);
        assert!(of("SystemOverlay_00", "x").overlay);
        assert_eq!(of("Something_00", "x"), Class::default());
    }

    #[test]
    fn every_stock_pause_page_has_a_spreading_tab_and_a_page_layout() {
        for page in STOCK_PAGES {
            assert_eq!(of("MenuOverlay_00", page.tab_pane).rule, Rule::Spread);
            let kind = if page.id == PageId::System { LayoutKind::Canvas } else { LayoutKind::Page };
            assert_eq!(of(page.layout, "RootPane").lkind, kind);
        }
        assert_eq!(of("MenuOverlay_00", "Pa_Category_04").rule, Rule::None);
    }

    #[test]
    fn the_map() {
        let c = of("MapMenu_00", "N_InOut_00");
        assert!(c.map_layout && c.minimap_group && c.hud && !c.fitted_inside);
        assert!(of("MapMenu_00", "N_DungeonMap_00").fitted_inside);
        assert!(!of("PauseMenu_00", "N_DungeonMap_00").fitted_inside, "another layout's pane of that name");
        assert_eq!(of("MapMenu_00", "N_MapIcon_00").rule, Rule::KeepOrigin);
        assert_eq!(of("PaItemMenu_00", "N_ItemAll_00").rule, Rule::Left, "by its layout too");
        assert_eq!(of("PaCollectMenu_00", "N_ItemAll_00").rule, Rule::Right);
    }

    #[test]
    fn no_names_no_rule() {
        let c = Class::of(&TextNames { layout: Some("PlusMenu_00"), pane: None });
        assert_eq!(c.rule, Rule::None);
        assert_eq!(Class::of(&TextNames::default()), Class::default());
    }
}
