//! The widescreen rows (`gpu/vk/settings/widescreen.cpp`) as the mod's settings: Ultrawide menus, HUD
//! layout, the nine rows of the Custom placement and its reset; and the HUD area's two hidden rows. Keys, labels, help, choices and ranges are the rows'
//! own; the two that had an `HOS_OPT_*` number keep it for input movies recorded before.
//!
//! The placement rows had no number of their own: the host read the three groups packed
//! (`HOS_OPT_HUD_HEALTH`, `_BUTTONS`, `_MINIMAP`, 72 to 74, [`crate::hud::pack_placement`]), which the menu made from
//! them and no movie recorded.

use api::settings::SettingValue;

use crate::hud::pack_placement;

/// Ultrawide menus' key.
pub const ULTRAWIDE_MENUS: &str = "ultrawide_menus";
/// HUD layout's key.
pub const HUD_LAYOUT: &str = "hud_layout";
/// Reset HUD placement's key (a button).
pub const RESET_HUD_PLACEMENT: &str = "reset_hud_placement";
/// Fill title screen's key: the title screen's movies zoomed to a wider picture's width ([`crate::wide::movie`]).
pub const FILL_TITLE_SCREEN: &str = "fill_title_screen";

/// Hearts and magic: across, up, size.
pub const HEALTH: [&str; 3] = ["hud_health_x", "hud_health_y", "hud_health_scale"];
/// Action and item buttons: across, up, size.
pub const BUTTONS: [&str; 3] = ["hud_buttons_x", "hud_buttons_y", "hud_buttons_scale"];
/// Minimap: across, up, size.
pub const MINIMAP: [&str; 3] = ["hud_minimap_x", "hud_minimap_y", "hud_minimap_scale"];
/// The HUD area (hidden): its share of the picture's width and height, percent, that the HUD's sides and corners stay
/// inside ([`crate::picture::HudArea`]).
pub const HUD_AREA: [&str; 2] = ["hud_area_width", "hud_area_height"];

/// The old option numbers (`gpu/vk/vk_api.h`'s `HOS_OPT_*`).
pub mod legacy {
    /// `HOS_OPT_HUD_LAYOUT`.
    pub const HUD_LAYOUT: u16 = 71;
    /// `HOS_OPT_WIDE_MENUS`.
    pub const WIDE_MENUS: u16 = 102;
}

/// Ultrawide menus' value for Extended (`HOS_WIDE_MENUS_EXTENDED`).
pub const WIDE_MENUS_EXTENDED: i64 = 3;
/// HUD layout's value for Middle 16:9.
pub const HUD_LAYOUT_MIDDLE: i64 = 1;
/// HUD layout's value for Custom.
pub const HUD_LAYOUT_CUSTOM: i64 = 2;

/// A placement row's move range, percent.
pub const MOVE_RANGE: (i64, i64) = (-15, 15);
/// A placement row's size range, percent.
pub const SIZE_RANGE: (i64, i64) = (75, 125);
/// The HUD area's rows' range, percent.
pub const AREA_RANGE: (i64, i64) = (20, 100);

/// The HUD area the two rows give, in percent of the picture's width and height.
#[must_use]
#[allow(clippy::cast_precision_loss, reason = "a percent, 20 to 100")]
pub fn hud_area(width: i64, height: i64) -> crate::picture::HudArea {
    crate::picture::HudArea::new(width as f32 / 100.0, height as f32 / 100.0)
}

/// The placement rows' values to set for Reset HUD placement: no move, 100%.
#[must_use]
pub fn reset_values() -> Vec<(&'static str, SettingValue)> {
    [HEALTH, BUTTONS, MINIMAP]
        .into_iter()
        .flat_map(|g| [(g[0], SettingValue::Int(0)), (g[1], SettingValue::Int(0)), (g[2], SettingValue::Int(100))])
        .collect()
}

/// A group's three rows' values packed as the host read them (`menu_sync_hud_placement`).
#[must_use]
pub fn packed(x: i64, y: i64, scale: i64) -> i32 {
    let c = |v: i64| i32::try_from(v).unwrap_or(0);
    pack_placement(c(x), c(y), c(scale))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hud::DEFAULT_PLACEMENT;
    use api::settings::{Format, SettingDecl, SettingKind, Store};

    fn settings() -> Vec<SettingDecl> {
        crate::manifest().settings.into_owned()
    }

    #[test]
    fn its_sites_and_ranges_are_the_codes() {
        let m = crate::manifest();
        assert_eq!(m.sites.as_ref(), crate::sites::SITES, "the sites its handlers use");
        for d in &m.settings[2..11] {
            let (lo, hi) = if d.key.ends_with("_scale") { SIZE_RANGE } else { MOVE_RANGE };
            assert_eq!(d.kind, SettingKind::Slider { lo, hi, step: 1 }, "{}", d.key);
        }
        let ids: Vec<Option<u16>> = m.settings[..2].iter().map(|d| d.legacy_id).collect();
        assert_eq!(ids, [Some(legacy::WIDE_MENUS), Some(legacy::HUD_LAYOUT)]);
    }

    #[test]
    fn the_rows_keep_their_keys() {
        let keys: Vec<String> = settings().into_iter().map(|s| s.key.into_owned()).collect();
        assert_eq!(
            keys,
            [
                "ultrawide_menus",
                "hud_layout",
                "hud_health_x",
                "hud_health_y",
                "hud_health_scale",
                "hud_buttons_x",
                "hud_buttons_y",
                "hud_buttons_scale",
                "hud_minimap_x",
                "hud_minimap_y",
                "hud_minimap_scale",
                "reset_hud_placement",
                "fill_title_screen",
                "hud_area_width",
                "hud_area_height",
            ]
        );
    }

    #[test]
    fn the_hud_areas_rows_are_hidden_shares_of_the_whole_picture_by_default() {
        let s = settings();
        let rows: Vec<&SettingDecl> = s.iter().filter(|d| HUD_AREA.contains(&d.key.as_ref())).collect();
        assert_eq!(rows.len(), 2);
        for d in rows {
            assert!(d.native.hidden, "{}", d.key);
            assert_eq!(d.kind, SettingKind::Slider { lo: AREA_RANGE.0, hi: AREA_RANGE.1, step: 1 }, "{}", d.key);
            assert_eq!(d.default, SettingValue::Int(100), "{}: the whole picture", d.key);
        }
        assert!(hud_area(100, 100).whole());
        assert_eq!(hud_area(60, 50), crate::picture::HudArea { w: 0.6, h: 0.5 });
        #[allow(clippy::cast_possible_truncation, reason = "a fifth")]
        let smallest = (crate::picture::HudArea::SMALLEST * 100.0).round() as i64;
        assert_eq!(AREA_RANGE.0, smallest, "the rows stop where the area does");
        assert_eq!(hud_area(5, 500), crate::picture::HudArea { w: crate::picture::HudArea::SMALLEST, h: 1.0 }, "held");
    }

    #[test]
    fn the_numbered_rows_keep_their_numbers_and_defaults() {
        let s = settings();
        assert_eq!((s[0].legacy_id, &s[0].default), (Some(102), &SettingValue::Int(1)), "Centred, blurred sides");
        assert_eq!((s[1].legacy_id, &s[1].default), (Some(71), &SettingValue::Int(0)), "Screen's edges");
        assert!(s[2..12].iter().all(|r| r.legacy_id.is_none() && r.shown_if.as_deref() == Some(HUD_LAYOUT)));
        assert_eq!(
            (s[12].legacy_id, &s[12].default, s[12].shown_if.as_deref()),
            (None, &SettingValue::Bool(true), None)
        );
        assert!(
            s[2..11].iter().all(|r| r.format == Format::PERCENT),
            "the placement rows read in percent, as the menu showed them"
        );
        assert!(s.iter().all(|r| r.store == Store::Options && r.preset_exempt && !r.restart));
    }

    #[test]
    fn a_reset_packs_to_the_default() {
        let v = reset_values();
        assert_eq!(v.len(), 9);
        let get = |k: &str| match v.iter().find(|(key, _)| *key == k).map(|(_, v)| v) {
            Some(SettingValue::Int(i)) => *i,
            _ => panic!("{k}"),
        };
        assert_eq!(packed(get(HEALTH[0]), get(HEALTH[1]), get(HEALTH[2])), DEFAULT_PLACEMENT);
        assert_eq!(packed(-15, 15, 125), (-15 + 16) | (31 << 6) | (125 << 12));
    }
}
