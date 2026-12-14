//! A registry snapshot for the developer inspector. No inspector work runs until requested.

use super::{Arc, Entry, FooterAction, PageId, REGISTRY, STOCK_PAGES, Tab, entries, lock};

/// The live layout and the registrations the developer can inspect, even on a stock-only layout.
pub struct Snapshot {
    /// The pause menu is open on a stock category or hosted page.
    pub open: bool,
    /// The open layout has the panes needed for page jumps.
    pub supports_pages: bool,
    /// Stock and registered tabs in navigation order, including hidden registrations.
    pub pages: Vec<Row>,
}

/// One stock or registered tab, including hidden registrations.
pub struct Row {
    /// Opaque selection token. The generation changes when a mod reloads.
    pub key: String,
    /// The mod id, absent on a stock tab.
    pub owner: Option<String>,
    /// The stock tab name or local page id.
    pub id: String,
    /// The mod's caption or the stock tab's display name.
    pub label: String,
    /// The registration's visibility setting, independent of the current layout.
    pub visible: bool,
    /// Whether the current pause body belongs to this tab.
    pub active: bool,
    /// Registered actions, excluding the native Back prompt.
    pub footer: Arc<Vec<FooterAction>>,
}

pub(super) fn stock_id(page: PageId) -> &'static str {
    match page {
        PageId::Collection => "collection",
        PageId::Equipment => "equipment",
        PageId::Items => "items",
        PageId::System => "system",
    }
}

/// The current menu and all registrations in tab order. Release the lock before formatting the rows.
pub fn snapshot() -> Snapshot {
    let paused = super::menu_open();
    let (open, supports_pages, active, pages) = {
        let mut r = lock(&REGISTRY);
        let open = paused && r.scene.screen != 0 && r.scene.native.is_some();
        let now = r.scene.now();
        let stock = r.scene.painted_native.or(r.scene.native);
        let active = r.scene.pose(now).page.map(Tab::Custom).or_else(|| stock.map(Tab::Page));
        (open, open && r.supports_pages(), active, Arc::clone(&r.pages))
    };
    let rows = entries(&pages, true)
        .map(|entry| {
            let active = open && Some(entry.tab(&pages)) == active;
            match entry {
                Entry::Stock(page) => {
                    let id = stock_id(page);
                    let mut label = id.to_owned();
                    label[..1].make_ascii_uppercase();
                    Row {
                        key: id.into(),
                        id: id.into(),
                        label,
                        owner: None,
                        active,
                        visible: true,
                        footer: Arc::default(),
                    }
                }
                Entry::Custom(i) => {
                    let p = &pages[i];
                    Row {
                        key: p.key.to_string(),
                        id: p.id.clone(),
                        label: p.label.clone(),
                        owner: Some(p.owner.clone()),
                        visible: p.visible,
                        active,
                        footer: Arc::clone(&p.footer),
                    }
                }
            }
        })
        .collect();
    Snapshot { open, supports_pages, pages: rows }
}

/// Use the same registration and cooldown checks as a clicked tab. Stale tokens never follow a reused id.
pub fn select_page(key: &str) -> bool {
    if host_sys::movie::playing() || !super::menu_open() {
        return false;
    }
    let (screen, now) = {
        let mut r = lock(&REGISTRY);
        (r.scene.screen, r.scene.now())
    };
    select_on_screen(screen, key, now)
}

pub(in crate::menus) fn select_on_screen(screen: u64, key: &str, now: i64) -> bool {
    let tab = if let Some(stock) = STOCK_PAGES.iter().find(|page| stock_id(page.id) == key) {
        Tab::Page(stock.id)
    } else if let Ok(key) = key.parse::<u64>() {
        Tab::Custom(key)
    } else {
        return false;
    };
    lock(&REGISTRY).select_on_screen(screen, tab, now)
}
